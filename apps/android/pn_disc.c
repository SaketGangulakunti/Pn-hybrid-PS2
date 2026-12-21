/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Canonical ISO9660 disc layer. See pnrt/pn_disc.h for the contract.
 *
 * Deliberately memcpy/strlen-free (manual byte loops) so the object links
 * into the bare-metal native executable where no libc is available.
 * Stack use: ~2.4 KB per active sector staging; walk/iter nest per
 * directory level (hosted use). */
#include "pnrt/pn_disc.h"

/* ---- tiny helpers ------------------------------------------------------- */
static void pn_copy_bytes(uint8_t* dst, const uint8_t* src, uint32_t n) {
  uint32_t i;
  for (i = 0; i < n; i++) dst[i] = src[i];
}

static uint32_t rd_le32(const uint8_t* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

static char lc(char c) {
  if (c >= 'A' && c <= 'Z') return (char)(c + 32);
  return c;
}

static uint32_t str_len(const char* s) {
  uint32_t n = 0;
  while (s[n]) n++;
  return n;
}

/* ISO9660 self (".") and parent ("..") records: the name field is the
 * single byte 0x00 / 0x01, not an ASCII dot. */
static int rec_is_self_parent(const uint8_t* r) {
  return r[32] == 1 && r[33] < 2;
}

/* Case-insensitive compare of an ISO9660 directory-record name against a
 * NUL-terminated query; ";N" version suffixes and space padding ignored. */
static int iso_name_eq(const char* rec, uint32_t nlen, const char* q) {
  uint32_t i;
  for (i = 0; i < nlen; i++) {
    char c = rec[i];
    if (c == ';' || c == ' ') break;
    if (*q == 0) return 0; /* record longer than query */
    if (lc(c) != lc(*q)) return 0;
    q++;
  }
  return (*q == 0 || *q == ';');
}

static int pvd_ok(const uint8_t* pvd) {
  return pvd[0] == 1 && pvd[1] == 'C' && pvd[2] == 'D' && pvd[3] == '0' &&
         pvd[4] == '0' && pvd[5] == '1' && pvd[6] == 1;
}

/* field-by-field copies: keep the object free of memset/memcpy calls so it
 * links into the bare-metal executable (no libc, direct ld) */
static void disc_reset(pn_disc* d) {
  d->read = 0;
  d->ctx = 0;
  d->mode = 0;
  d->pregap = 0;
  d->units = 0;
  d->root_lba = 0;
  d->root_len = 0;
  d->volume_id[0] = 0;
}

static void file_copy(pn_disc_file* dst, const pn_disc_file* src) {
  uint32_t i;
  dst->n_extents = src->n_extents;
  for (i = 0; i < PN_DISC_MAX_EXTENTS; i++) {
    dst->extents[i].lba = src->extents[i].lba;
    dst->extents[i].len = src->extents[i].len;
  }
  dst->size = src->size;
  dst->flags = src->flags;
}

/* ---- sector access ------------------------------------------------------ */
static int sector_unit(const pn_disc* d, uint32_t lba, uint64_t* unit) {
  if (d->mode == PN_DISC_MODE_2048) {
    *unit = (uint64_t)lba;
  } else {
    *unit = (uint64_t)lba + (d->pregap ? 150u : 0u);
  }
  if (d->units != 0 && *unit >= d->units) return PN_DISC_ERR_IO;
  return PN_DISC_OK;
}

int pn_disc_read_sector(pn_disc* d, uint32_t lba, uint8_t* buf2048) {
  uint64_t unit;
  if (sector_unit(d, lba, &unit) != PN_DISC_OK) return PN_DISC_ERR_IO;
  if (d->mode == PN_DISC_MODE_2048)
    return d->read(d->ctx, unit, buf2048) == 0 ? PN_DISC_OK : PN_DISC_ERR_IO;
  {
    uint8_t raw[PN_DISC_RAW_SECTOR];
    uint32_t data_off;
    if (d->read(d->ctx, unit, raw) != 0) return PN_DISC_ERR_IO;
    /* raw sector: [0..11] sync, [12..14] MSF, [15] mode */
    if (raw[15] == 1) {
      data_off = 16; /* Mode1 */
    } else if (raw[15] == 2) {
      data_off = 24; /* Mode2/Form1 (8-byte subheader before user data) */
    } else {
      return PN_DISC_ERR_IO; /* XA Form2 / audio: not an ISO9660 data sector */
    }
    pn_copy_bytes(buf2048, raw + data_off, PN_DISC_SECTOR);
    return PN_DISC_OK;
  }
}

/* ---- open --------------------------------------------------------------- */
static int open_try(pn_disc* d, pn_disc_read_fn read, void* ctx, uint32_t mode,
                    uint32_t pregap, uint64_t units) {
  uint8_t pvd[PN_DISC_SECTOR];
  const uint8_t* root;
  uint32_t i;
  uint64_t unit;

  d->read = read;
  d->ctx = ctx;
  d->mode = mode;
  d->pregap = pregap;
  d->units = units;
  if (sector_unit(d, 16, &unit) != PN_DISC_OK) return PN_DISC_ERR_IO;
  if (mode == PN_DISC_MODE_2048) {
    if (read(ctx, unit, pvd) != 0) return PN_DISC_ERR_NOT_ISO;
  } else {
    uint8_t raw[PN_DISC_RAW_SECTOR];
    if (read(ctx, unit, raw) != 0) return PN_DISC_ERR_NOT_ISO;
    if (raw[15] == 1) pn_copy_bytes(pvd, raw + 16, PN_DISC_SECTOR);
    else if (raw[15] == 2) pn_copy_bytes(pvd, raw + 24, PN_DISC_SECTOR);
    else return PN_DISC_ERR_NOT_ISO;
  }
  if (!pvd_ok(pvd)) return PN_DISC_ERR_NOT_ISO;

  root = pvd + 156; /* root directory record */
  if (root[0] < 34) return PN_DISC_ERR_NOT_ISO;
  d->root_lba = rd_le32(root + 2);
  d->root_len = rd_le32(root + 10);

  for (i = 0; i < 32; i++) d->volume_id[i] = ' ';
  d->volume_id[32] = 0;
  pn_copy_bytes((uint8_t*)d->volume_id, pvd + 40, 32);
  i = 32;
  while (i > 0 && d->volume_id[i - 1] == ' ') i--;
  d->volume_id[i] = 0;
  return PN_DISC_OK;
}

int pn_disc_open(pn_disc* d, pn_disc_read_fn read, void* ctx, uint32_t mode,
                 uint32_t pregap, uint64_t units) {
  disc_reset(d);
  if (!read) return PN_DISC_ERR_IO;
  if (open_try(d, read, ctx, mode, pregap, units) == PN_DISC_OK)
    return PN_DISC_OK;
  if (mode == PN_DISC_MODE_RAW) {
    /* dumps sometimes include the 150-sector pregap (or claim not to) */
    if (open_try(d, read, ctx, mode, pregap ? 0 : 1, units) == PN_DISC_OK)
      return PN_DISC_OK;
  }
  disc_reset(d);
  return PN_DISC_ERR_NOT_ISO;
}

/* UDF-only diagnostic: sectors 16..18 carry ECMA-167 volume-structure
 * descriptors (BEA01 / NSR02 / NSR03 / TEA01) at offset 1 where an
 * ISO9660 PVD would sit. Call only after pn_disc_open failed. */
int pn_disc_udf_only(pn_disc_read_fn read, void* ctx, uint32_t mode,
                     uint32_t pregap) {
  static const char* kSigs[4] = {"BEA01", "NSR02", "NSR03", "TEA01"};
  uint32_t lba, s;
  uint8_t sec[PN_DISC_RAW_SECTOR];
  uint64_t unit;
  for (lba = 16; lba <= 18; lba++) {
    unit = (mode == PN_DISC_MODE_2048)
               ? (uint64_t)lba
               : ((uint64_t)lba + (pregap ? 150u : 0u));
    if (read(ctx, unit, sec) != 0) return 0;
    if (mode == PN_DISC_MODE_RAW) {
      if (sec[15] == 1) pn_copy_bytes(sec, sec + 16, PN_DISC_SECTOR);
      else if (sec[15] == 2) pn_copy_bytes(sec, sec + 24, PN_DISC_SECTOR);
      else return 0;
    }
    for (s = 0; s < 4; s++) {
      const char* sig = kSigs[s];
      if (sec[0] == 0 && sec[1] == sig[0] && sec[2] == sig[1] &&
          sec[3] == sig[2] && sec[4] == sig[3] && sec[5] == sig[4])
        return 1;
    }
  }
  return 0;
}

/* ---- directory record iterator -------------------------------------------
 * Walks the records of a directory file (multi-extent aware), staging one
 * sector at a time. The record returned by pn_dir_next_record stays valid
 * until the next call (it points into the staged sector). */
typedef struct pn_dir_iter {
  pn_disc* d;
  const pn_disc_file* dir;
  uint32_t extent;         /* current extent index */
  uint32_t sec_in_extent; /* sectors consumed of the current extent */
  uint32_t rec_pos;       /* consumed bytes of the staged sector */
  uint8_t sec[PN_DISC_SECTOR];
  int sec_valid;
} pn_dir_iter;

/* 1 = record fetched, 0 = directory exhausted, negative = error */
static int pn_dir_next_record(pn_dir_iter* it, const uint8_t** rec) {
  for (;;) {
    if (it->sec_valid && it->rec_pos >= PN_DISC_SECTOR) it->sec_valid = 0;
    if (!it->sec_valid) {
      int staged = 0;
      while (it->extent < it->dir->n_extents && !staged) {
        const pn_disc_extent* e = &it->dir->extents[it->extent];
        uint32_t nsec = (e->len + PN_DISC_SECTOR - 1) / PN_DISC_SECTOR;
        if (it->sec_in_extent < nsec) {
          if (pn_disc_read_sector(it->d, e->lba + it->sec_in_extent,
                                  it->sec) != PN_DISC_OK)
            return PN_DISC_ERR_IO;
          it->sec_in_extent++;
          it->rec_pos = 0;
          it->sec_valid = 1;
          staged = 1;
        } else {
          it->extent++;
        }
      }
      if (!staged) return 0; /* all extents done */
    }
    {
      uint32_t reclen = it->sec[it->rec_pos];
      if (reclen == 0) { /* zero pad: records never straddle sectors */
        it->sec_valid = 0;
        continue;
      }
      if (reclen > PN_DISC_SECTOR || it->rec_pos + reclen > PN_DISC_SECTOR) {
        it->sec_valid = 0; /* malformed: resync on the next sector */
        continue;
      }
      *rec = it->sec + it->rec_pos;
      it->rec_pos += reclen;
      return 1;
    }
  }
}

typedef struct pn_dir_scan {
  pn_dir_iter it;
  int have; /* cur holds an entry being extended by continuation records */
  pn_disc_file cur;
  char cur_name[64];
} pn_dir_scan;

static void scan_init(pn_dir_scan* sc, pn_disc* d, const pn_disc_file* dir) {
  sc->it.d = d;
  sc->it.dir = dir;
  sc->it.extent = 0;
  sc->it.sec_in_extent = 0;
  sc->it.rec_pos = 0;
  sc->it.sec_valid = 0;
  sc->have = 0;
  sc->cur.n_extents = 0;
  sc->cur.size = 0;
  sc->cur.flags = 0;
  sc->cur_name[0] = 0;
}

/* Fill f/name from a raw directory record (first extent). */
static void rec_parse(const uint8_t* r, pn_disc_file* f, char* name) {
  uint32_t nlen = r[32];
  uint32_t i;
  if (nlen > 63) nlen = 63;
  f->n_extents = 1;
  f->extents[0].lba = rd_le32(r + 2);
  f->extents[0].len = rd_le32(r + 10);
  f->size = rd_le32(r + 10);
  f->flags = r[25];
  for (i = 0; i < nlen; i++) name[i] = (char)r[33 + i];
  name[nlen] = 0;
}

/* Next aggregated entry. 1 = fetched, 0 = end, negative = error. Consecutive
 * same-name records (multi-extent files, flags bit7) are merged. */
static int scan_next(pn_dir_scan* sc, pn_disc_file* out, char* name_buf,
                     uint32_t name_cap) {
  const uint8_t* r;
  uint32_t i;
  int rc;

  for (;;) {
    if (!sc->have) {
      rc = pn_dir_next_record(&sc->it, &r);
      if (rc == 0) return 0;
      if (rc < 0) return rc;
      if (rec_is_self_parent(r)) continue;
      rec_parse(r, &sc->cur, sc->cur_name);
      sc->have = 1;
      continue; /* see whether continuation records follow */
    }
    /* have an entry: peek at the following record */
    rc = pn_dir_next_record(&sc->it, &r);
    if (rc == 0) break; /* end of directory: flush */
    if (rc < 0) return rc;
    if (rec_is_self_parent(r)) continue; /* never separates a file run */
    {
      pn_disc_file nf;
      char nm[64];
      uint32_t nl;
      rec_parse(r, &nf, nm);
      nl = str_len(nm);
      if (iso_name_eq(nm, nl, sc->cur_name)) {
        /* continuation record of the same multi-extent file */
        if (sc->cur.n_extents < PN_DISC_MAX_EXTENTS) {
          sc->cur.extents[sc->cur.n_extents] = nf.extents[0];
          sc->cur.size += nf.extents[0].len;
          sc->cur.n_extents++;
        }
        continue;
      }
      /* name change: flush the current entry and adopt this record */
      file_copy(out, &sc->cur);
      for (i = 0; i + 1 < name_cap && sc->cur_name[i]; i++)
        name_buf[i] = sc->cur_name[i];
      name_buf[i] = 0;
      file_copy(&sc->cur, &nf);
      for (i = 0; nm[i] && i + 1 < sizeof sc->cur_name; i++)
        sc->cur_name[i] = nm[i];
      sc->cur_name[i] = 0;
      return 1;
    }
  }
  /* flush */
  file_copy(out, &sc->cur);
  for (i = 0; i + 1 < name_cap && sc->cur_name[i]; i++)
    name_buf[i] = sc->cur_name[i];
  name_buf[i] = 0;
  sc->have = 0;
  return 1;
}

/* ---- lookup -------------------------------------------------------------- */
static int lookup_in_dir(pn_disc* d, const pn_disc_file* dir, const char* comp,
                         pn_disc_file* out) {
  pn_dir_scan sc;
  char name[64];
  int rc;

  scan_init(&sc, d, dir);
  for (;;) {
    pn_disc_file f;
    rc = scan_next(&sc, &f, name, sizeof name);
    if (rc == 0) return PN_DISC_ERR_NOENT;
    if (rc < 0) return rc;
    if (iso_name_eq(name, str_len(name), comp)) {
      file_copy(out, &f);
      return PN_DISC_OK;
    }
  }
}

int pn_disc_lookup(pn_disc* d, const char* path, pn_disc_file* out) {
  pn_disc_file cur;
  const char* p = path ? path : "";
  const char* q = p;

  cur.n_extents = 1;
  cur.extents[0].lba = d->root_lba;
  cur.extents[0].len = d->root_len;
  cur.size = d->root_len;
  cur.flags = PN_DISC_F_DIR;

  /* drop "cdrom0:" style device prefixes */
  while (*q && *q != ':' && *q != '\\' && *q != '/') q++;
  if (*q == ':') p = q + 1;

  for (;;) {
    char comp[64];
    uint32_t n = 0;
    while (*p == '\\' || *p == '/') p++;
    if (!*p) break;
    while (*p && *p != '\\' && *p != '/' && n + 1 < sizeof comp)
      comp[n++] = *p++;
    comp[n] = 0;
    if (n == 0) break;
    {
      int rc = lookup_in_dir(d, &cur, comp, out);
      if (rc != PN_DISC_OK) return rc;
      file_copy(&cur, out);
    }
    if (!*p) { /* last component resolved */
      file_copy(out, &cur);
      return PN_DISC_OK;
    }
  }
  file_copy(out, &cur); /* path ended on the directory itself */
  return PN_DISC_OK;
}

/* ---- file data ----------------------------------------------------------- */
uint64_t pn_disc_pread(pn_disc* d, const pn_disc_file* f, uint64_t off,
                       uint8_t* buf, uint64_t cap) {
  uint8_t sec[PN_DISC_SECTOR];
  uint64_t done = 0, file_off = 0;
  uint32_t e;

  if (off >= f->size) return 0;
  if (off + cap > f->size) cap = f->size - off;

  for (e = 0; e < f->n_extents && done < cap; e++) {
    const pn_disc_extent* ext = &f->extents[e];
    uint64_t ext_end = file_off + ext->len;
    if (off + done < ext_end) {
      uint64_t pos = (off + done) - file_off;
      while (pos < ext->len && done < cap) {
        uint32_t lba = ext->lba + (uint32_t)(pos / PN_DISC_SECTOR);
        uint32_t in_sec = (uint32_t)(pos % PN_DISC_SECTOR);
        uint32_t chunk = PN_DISC_SECTOR - in_sec;
        if (chunk > ext->len - pos) chunk = (uint32_t)(ext->len - pos);
        if (chunk > cap - done) chunk = (uint32_t)(cap - done);
        if (in_sec == 0 && chunk == PN_DISC_SECTOR) {
          if (pn_disc_read_sector(d, lba, buf + done) != PN_DISC_OK) return done;
        } else {
          if (pn_disc_read_sector(d, lba, sec) != PN_DISC_OK) return done;
          pn_copy_bytes(buf + done, sec + in_sec, chunk);
        }
        pos += chunk;
        done += chunk;
      }
    }
    file_off = ext_end;
  }
  return done;
}

int pn_disc_read_file(pn_disc* d, const pn_disc_file* f, uint8_t* buf,
                      uint64_t cap, uint64_t* out_len) {
  if (cap < f->size) return PN_DISC_ERR_SMALL;
  if (f->size > 0) {
    if (pn_disc_pread(d, f, 0, buf, f->size) != f->size) return PN_DISC_ERR_IO;
  }
  if (out_len) *out_len = f->size;
  return PN_DISC_OK;
}

/* ---- enumeration --------------------------------------------------------- */
int pn_disc_iter_dir(pn_disc* d, const pn_disc_file* dir, const char* dir_path,
                     pn_disc_visit_fn visit, void* user) {
  pn_dir_scan sc;
  char name[64];
  int rc;

  scan_init(&sc, d, dir);
  for (;;) {
    pn_disc_file f;
    rc = scan_next(&sc, &f, name, sizeof name);
    if (rc == 0) return PN_DISC_OK;
    if (rc < 0) return rc;
    rc = visit(user, dir_path, name, &f);
    if (rc != 0) return rc;
  }
}

typedef struct pn_walk_ctx {
  pn_disc* d;
  pn_disc_visit_fn visit; /* user callback */
  void* user;
  int depth;
} pn_walk_ctx;

/* join dir_path and name into out ("/" separator, empty dir_path = root) */
static void path_join(char* out, uint32_t cap, const char* dir_path,
                      const char* name) {
  uint32_t i = 0;
  if (dir_path && dir_path[0]) {
    while (dir_path[i] && i + 1 < cap) {
      out[i] = dir_path[i];
      i++;
    }
    if (i + 1 < cap && out[i - 1] != '/') out[i++] = '/';
  }
  {
    uint32_t j = 0;
    while (name[j] && i + 1 < cap) out[i++] = name[j++];
  }
  out[i] = 0;
}

static int walk_visit(void* user, const char* dir_path, const char* name,
                      const pn_disc_file* f) {
  pn_walk_ctx* w = (pn_walk_ctx*)user;
  int rc = w->visit(w->user, dir_path, name, f);
  if (rc != 0) return rc;
  if ((f->flags & PN_DISC_F_DIR) && w->depth < 16) {
    char sub[512];
    pn_disc_file dir;
    path_join(sub, sizeof sub, dir_path, name);
    if (pn_disc_lookup(w->d, sub, &dir) == PN_DISC_OK) {
      w->depth++;
      rc = pn_disc_iter_dir(w->d, &dir, sub, walk_visit, w);
      w->depth--;
      if (rc != 0) return rc;
    }
  }
  return 0;
}

int pn_disc_walk(pn_disc* d, const char* path, pn_disc_visit_fn visit,
                 void* user) {
  pn_walk_ctx w;
  pn_disc_file root;
  int rc;

  rc = pn_disc_lookup(d, path ? path : "", &root);
  if (rc != PN_DISC_OK) return rc;
  if (!(root.flags & PN_DISC_F_DIR)) return PN_DISC_ERR_NOENT;

  w.d = d;
  w.visit = visit;
  w.user = user;
  w.depth = 0;
  {
    const char* s = path ? path : "";
    char clean[512];
    uint32_t i = 0;
    while (*s == '/' || *s == '\\') s++; /* the walk path joins on "/" */
    while (s[i] && i + 1 < sizeof clean) {
      clean[i] = s[i];
      i++;
    }
    clean[i] = 0;
    rc = pn_disc_iter_dir(d, &root, clean, walk_visit, &w);
  }
  return rc;
}

/* ---- SYSTEM.CNF boot chain ------------------------------------------------ */
static int cnf_key_eq(const char* key, uint32_t klen, const char* want) {
  uint32_t i;
  if (klen > 32) return 0;
  for (i = 0; i < klen; i++) {
    if (key[i] == ' ' || key[i] == '\t') break;
    if (!want[i]) return 0;
    if (lc(key[i]) != lc(want[i])) return 0;
  }
  return want[i] == 0;
}

static void cnf_copy_value(char* out, uint32_t cap, const char* line,
                           uint32_t vstart, uint32_t vend) {
  uint32_t n = vend - vstart;
  uint32_t j;
  if (cap == 0) return;
  if (n >= cap) n = cap - 1;
  for (j = 0; j < n; j++) out[j] = line[vstart + j];
  out[n] = 0;
}

int pn_disc_boot(pn_disc* d, char* out_boot, uint32_t cap) {
  uint8_t cnf[4096];
  pn_disc_file f;
  uint64_t len = 0;
  uint32_t pos;
  int have_boot2 = 0, have_boot1 = 0;
  int rc;

  rc = pn_disc_lookup(d, "SYSTEM.CNF", &f);
  if (rc == PN_DISC_ERR_NOENT) return PN_DISC_ERR_NO_CNF;
  if (rc != PN_DISC_OK) return rc;
  if (f.size > sizeof cnf) return PN_DISC_ERR_SMALL;
  rc = pn_disc_read_file(d, &f, cnf, sizeof cnf, &len);
  if (rc != PN_DISC_OK) return rc;

  pos = 0;
  while (pos < (uint32_t)len) {
    uint32_t lend = pos;
    const char* line;
    uint32_t kstart, kend, vstart, vend;
    while (lend < (uint32_t)len && cnf[lend] != '\n' && cnf[lend] != '\r')
      lend++;
    line = (const char*)cnf + pos;

    kstart = 0;
    while (kstart < lend - pos &&
           (line[kstart] == ' ' || line[kstart] == '\t'))
      kstart++;
    kend = kstart;
    while (kend < lend - pos && line[kend] != '=') kend++;
    if (kend >= lend - pos) { /* no '=' on this line */
      pos = lend + 1;
      continue;
    }
    vstart = kend + 1;
    while (vstart < lend - pos && (line[vstart] == ' ' || line[vstart] == '\t'))
      vstart++;
    vend = lend - pos;
    while (vend > vstart && (line[vend - 1] == ' ' || line[vend - 1] == '\t'))
      vend--;

    if (cnf_key_eq(line + kstart, kend - kstart, "BOOT2") && !have_boot2) {
      cnf_copy_value(out_boot, cap, line, vstart, vend);
      have_boot2 = 1;
    } else if (cnf_key_eq(line + kstart, kend - kstart, "BOOT") && !have_boot1) {
      cnf_copy_value(out_boot, cap, line, vstart, vend);
      have_boot1 = 1;
    }
    pos = lend + 1;
  }
  if (have_boot2) return PN_DISC_OK;
  if (have_boot1) return PN_DISC_BOOT_PS1;
  return PN_DISC_ERR_NO_CNF;
}

/* ---- runtime-installed disc singleton ------------------------------------- */
static struct {
  const uint8_t* p;
  uint64_t n;
} g_disc_mem;

static int mem_read_2048(void* ctx, uint64_t unit, uint8_t* buf) {
  (void)ctx;
  if (g_disc_mem.n == 0 || (unit + 1) * PN_DISC_SECTOR > g_disc_mem.n)
    return 1;
  pn_copy_bytes(buf, g_disc_mem.p + unit * PN_DISC_SECTOR, PN_DISC_SECTOR);
  return 0;
}

static pn_disc g_installed;
static int g_installed_present = 0;

int pnrt_install_disc(const uint8_t* iso2048_bytes, uint64_t len) {
  if (!iso2048_bytes || len < 17ull * PN_DISC_SECTOR) return PN_DISC_ERR_SMALL;
  g_disc_mem.p = iso2048_bytes;
  g_disc_mem.n = len;
  if (pn_disc_open(&g_installed, mem_read_2048, 0, PN_DISC_MODE_2048, 0,
                   len / PN_DISC_SECTOR) != PN_DISC_OK) {
    g_installed_present = 0;
    g_disc_mem.p = 0;
    g_disc_mem.n = 0;
    return PN_DISC_ERR_NOT_ISO;
  }
  g_installed_present = 1;
  return PN_DISC_OK;
}

int pnrt_disc_present(void) { return g_installed_present; }

const pn_disc* pnrt_disc_get(void) {
  return g_installed_present ? &g_installed : 0;
}
