// SPDX-License-Identifier: GPL-3.0-or-later
#include "pn/binary.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <memory>
#include <stdexcept>

#include <sys/stat.h>

#include <zlib.h>

extern "C" {
#include "pnrt/pn_disc.h"
}

namespace pn {

namespace {

// ------------------------------------------------------------- sha256 ----
struct Sha256 {
  uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  uint64_t total = 0;
  uint8_t buf[64] = {0};
  size_t fill = 0;

  static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
  void block(const uint8_t* p) {
    static const uint32_t K[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
        0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
        0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
        0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
        0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
        0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
        0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
        0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
        0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
      w[i] = (uint32_t(p[i * 4]) << 24) | (uint32_t(p[i * 4 + 1]) << 16) |
             (uint32_t(p[i * 4 + 2]) << 8) | uint32_t(p[i * 4 + 3]);
    for (int i = 16; i < 64; i++) {
      uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
      uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
      uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
      uint32_t ch = (e & f) ^ (~e & g);
      uint32_t t1 = hh + S1 + ch + K[i] + w[i];
      uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
      uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
      uint32_t t2 = S0 + mj;
      hh = g; g = f; f = e; e = d + t1;
      d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
  }
  void update(const uint8_t* p, size_t n) {
    total += n;
    while (n) {
      size_t take = std::min<size_t>(64 - fill, n);
      std::memcpy(buf + fill, p, take);
      fill += take; p += take; n -= take;
      if (fill == 64) { block(buf); fill = 0; }
    }
  }
  std::string hex() {
    uint64_t bits = total * 8;
    uint8_t pad = 0x80;
    update(&pad, 1);
    uint8_t z = 0;
    while (fill != 56) update(&z, 1);
    uint8_t lenb[8];
    for (int i = 0; i < 8; i++) lenb[i] = uint8_t(bits >> (56 - i * 8));
    update(lenb, 8);
    char out[65];
    for (int i = 0; i < 8; i++)
      snprintf(out + i * 8, 9, "%08x", h[i]);
    return out;
  }
};

// ------------------------------------------------------------- helpers ----
bool looks_like_elf(const uint8_t* d, size_t n) {
  return n >= 16 && d[0] == 0x7F && d[1] == 'E' && d[2] == 'L' && d[3] == 'F';
}

bool looks_like_gzip(const uint8_t* d, size_t n) {
  return n >= 2 && d[0] == 0x1F && d[1] == 0x8B;
}

// ISO9660 PVD at byte offset `off` (LBA 16 of an ISO starting there)
bool pvd_at(const uint8_t* d, size_t n, size_t off) {
  const size_t pvd = off + 16 * 2048;
  if (n < pvd + 8) return false;
  return d[pvd] == 1 && d[pvd + 1] == 'C' && d[pvd + 2] == 'D' &&
         d[pvd + 3] == '0' && d[pvd + 4] == '0' && d[pvd + 5] == '1' &&
         d[pvd + 6] == 1;
}

// raw 2352-byte sector dump: sync pattern 00 FF*10 00 at the start of the
// first stored unit, or (for dumps that include the 150-sector pregap) at
// the first pregap unit followed by the 150 pause sectors
bool raw_sync_at(const uint8_t* d, size_t n) {
  static const uint8_t kSync[12] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                   0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
  if (n < 2352 * 17) return false;
  if (std::memcmp(d, kSync, 12) == 0) return true;
  if (n >= (150 + 17) * 2352 &&
      std::memcmp(d + 150 * 2352, kSync, 12) == 0)
    return true;
  return false;
}

std::vector<uint8_t> gunzip(const uint8_t* in, size_t in_n) {
  z_stream zs = {};
  if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK)
    throw std::runtime_error("gzip: inflateInit2 failed");
  zs.next_in = const_cast<Bytef*>(in);
  zs.avail_in = (uInt)in_n;
  std::vector<uint8_t> out;
  out.reserve(std::min<size_t>(in_n * 4, 256ull << 20));
  uint8_t buf[1 << 16];
  int rc = Z_OK;
  do {
    zs.next_out = buf;
    zs.avail_out = sizeof buf;
    rc = inflate(&zs, Z_NO_FLUSH);
    if (rc != Z_OK && rc != Z_STREAM_END && rc != Z_BUF_ERROR) {
      inflateEnd(&zs);
      throw std::runtime_error("gzip: corrupt or truncated stream");
    }
    out.insert(out.end(), buf, buf + (sizeof buf - zs.avail_out));
  } while (rc != Z_STREAM_END);
  inflateEnd(&zs);
  if (out.empty()) throw std::runtime_error("gzip: empty stream");
  return out;
}

std::vector<uint8_t> read_whole_file(const std::string& path) {
  FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) throw std::runtime_error(std::string("cannot open: ") + path);
  std::fseek(f, 0, SEEK_END);
  long sz = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  if (sz < 0) { std::fclose(f); throw std::runtime_error("cannot stat input"); }
  std::vector<uint8_t> v(static_cast<size_t>(sz));
  if (sz > 0 && v.size() &&
      std::fread(v.data(), 1, size_t(sz), f) != size_t(sz)) {
    std::fclose(f);
    throw std::runtime_error("short read on input");
  }
  std::fclose(f);
  return v;
}

std::string dirname_of(const std::string& path) {
  auto slash = path.find_last_of("/\\");
  return slash == std::string::npos ? std::string(".") : path.substr(0, slash);
}

std::string basename_of(const std::string& path) {
  auto slash = path.find_last_of("/\\");
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

bool has_ext(const std::string& name, const char* ext) {
  size_t dot = name.find_last_of('.');
  if (dot == std::string::npos) return false;
  std::string e = name.substr(dot + 1);
  if (e.size() != std::strlen(ext)) return false;
  for (size_t i = 0; i < e.size(); i++)
    if (std::tolower((unsigned char)e[i]) !=
        std::tolower((unsigned char)ext[i]))
      return false;
  return true;
}

// .cue sheet: find the first data track's FILE. Returns "" when not a cue.
std::string resolve_cue(const std::string& path, const std::vector<uint8_t>& f) {
  if (f.size() > (1 << 20) || f.size() < 8) return "";
  std::string s((const char*)f.data(), f.size());
  size_t at = 0;
  if (s.compare(0, 4, "FILE") == 0) {
    at = 0;
  } else {
    size_t nl = s.find("\nFILE");
    if (nl == std::string::npos) return "";
    at = nl + 1;
  }
  size_t eol = s.find('\n', at);
  std::string line = s.substr(at, eol == std::string::npos ? std::string::npos
                                                           : eol - at);
  size_t q1 = line.find('"');
  size_t q2 = q1 == std::string::npos ? std::string::npos : line.find('"', q1 + 1);
  std::string bin;
  if (q1 != std::string::npos && q2 != std::string::npos) {
    bin = line.substr(q1 + 1, q2 - q1 - 1);
  } else {
    /* unquoted form: FILE track1.bin BINARY */
    size_t b = line.find_first_not_of(" \t", 4);
    if (b == std::string::npos) return "";
    size_t e = line.find_first_of(" \t", b);
    bin = line.substr(b, e == std::string::npos ? std::string::npos : e - b);
  }
  if (bin.empty()) return "";
  return dirname_of(path) + "/" + bin;
}

}  // namespace

// exported sector reader: ctx = PnOpenedDisc* (see binary.hpp)
int pn_disc_host_read(void* ctx, uint64_t unit, uint8_t* buf) {
  PnOpenedDisc* od = (PnOpenedDisc*)ctx;
  if ((unit + 1) * od->src_unit > od->src_len) return 1;
  std::memcpy(buf, od->src_base + unit * od->src_unit, od->src_unit);
  return 0;
}

namespace {

// open `d,n` (already gunzipped if applicable) as one of the supported
// disc layouts. Returns false when the bytes are not a disc image at all;
// throws for UDF-only images. `od` must be stable and outlive od.d usage.
bool open_disc_core(PnOpenedDisc& od, const uint8_t* d, size_t n) {
  od.src_base = d;
  od.src_len = n;

  if (pvd_at(d, n, 0)) {
    od.src_unit = 2048;
    od.layout = "iso2048";
    od.skip = 0;
    od.units = n / 2048;
    if (pn_disc_open(&od.d, pn_disc_host_read, &od, PN_DISC_MODE_2048, 0,
                     n / 2048) != PN_DISC_OK)
      return false;
    return true;
  }
  if (raw_sync_at(d, n)) {
    od.src_unit = 2352;
    od.layout = "raw2352";
    od.skip = 0;
    od.units = 0;
    if (pn_disc_open(&od.d, pn_disc_host_read, &od, PN_DISC_MODE_RAW, 0,
                     n / 2352) != PN_DISC_OK)
      return false;
    od.units = od.d.units - (od.d.pregap ? 150ull : 0ull);
    return true;
  }
  // classic Nero NRG: the ISO9660 filesystem starts after a 300 KiB (or
  // 150 KiB) header block. The pn_disc source just skips the header.
  static const struct { size_t off; const char* name; } kHdr[] = {
      {614400, "nrg"}, {307200, "nrg-150k"}};
  for (auto& h : kHdr) {
    if (pvd_at(d, n, h.off)) {
      od.src_base = d + h.off;
      od.src_len = n - h.off;
      od.src_unit = 2048;
      od.layout = h.name;
      od.skip = (uint32_t)h.off;
      od.units = (n - h.off) / 2048;
      if (pn_disc_open(&od.d, pn_disc_host_read, &od, PN_DISC_MODE_2048, 0,
                       (n - h.off) / 2048) != PN_DISC_OK)
        return false;
      return true;
    }
  }
  // clear diagnostics for known-but-unsupported shapes
  {
    struct UdfCtx { const uint8_t* p; uint64_t n; } uc{d, n};
    auto udf_read = [](void* ctx, uint64_t unit, uint8_t* buf) -> int {
      UdfCtx* u = (UdfCtx*)ctx;
      if ((unit + 1) * 2048 > u->n) return 1;
      std::memcpy(buf, u->p + unit * 2048, 2048);
      return 0;
    };
    if (pn_disc_udf_only(udf_read, &uc, PN_DISC_MODE_2048, 0))
      throw std::runtime_error(
          "UDF-only disc image (no ISO9660 filesystem): re-dump as "
          "ISO9660 or ISO9660-bridged ISO (e.g. with ImgBurn) - PS2 "
          "titles mastered without an ISO9660 bridge are not supported");
  }
  return false;
}

std::vector<uint8_t> normalize_2048(pn_disc* d, uint64_t units) {
  std::vector<uint8_t> out;
  out.reserve(units ? (size_t)units * 2048 : 0);
  uint8_t sec[2048];
  for (uint64_t lba = 0; lba < units; lba++) {
    if (pn_disc_read_sector(d, (uint32_t)lba, sec) != PN_DISC_OK)
      throw std::runtime_error("disc read failed while normalizing sector " +
                               std::to_string(lba));
    out.insert(out.end(), sec, sec + 2048);
  }
  return out;
}

// root listing for error messages
std::string disc_root_names(pn_disc* d) {
  struct Ctx { std::string s; int n; } c;
  auto visit = [](void* user, const char*, const char* name,
                  const pn_disc_file* f) -> int {
    Ctx* c = (Ctx*)user;
    if (c->n++ < 12) {
      c->s += name;
      if (f->flags & PN_DISC_F_DIR) c->s += "/";
      c->s += " ";
    }
    return 0;
  };
  pn_disc_walk(d, "", visit, &c);
  return c.s.empty() ? "(empty root)" : c.s;
}

void fill_disc_info(PnLoadedBinary& out, const PnOpenedDisc& od, bool gz) {
  out.disc.layout = od.layout;
  out.disc.gz = gz;
  out.disc.units = od.units;
  out.disc.skip = od.skip;
  out.disc.volume_id = od.d.volume_id;
}

void load_disc_boot_elf(PnLoadedBinary& out, PnOpenedDisc& od) {
  char boot[128] = {0};
  int rc = pn_disc_boot(&od.d, boot, sizeof boot);
  if (rc == PN_DISC_BOOT_PS1)
    throw std::runtime_error(
        std::string("PlayStation 1 disc (SYSTEM.CNF has BOOT=, not BOOT2): "
                    "the EE recompiler handles PS2 MIPS III executables only "
                    "- PS1 R3000A discs are out of scope (boot: ") +
        boot + ")");
  if (rc == PN_DISC_ERR_NO_CNF)
    throw std::runtime_error("no SYSTEM.CNF in the disc (root: " +
                             disc_root_names(&od.d) + ")");
  if (rc != PN_DISC_OK)
    throw std::runtime_error("SYSTEM.CNF is unreadable (rc=" +
                             std::to_string(rc) + ")");
  out.iso_boot_file = boot;

  pn_disc_file f;
  rc = pn_disc_lookup(&od.d, boot, &f);
  if (rc != PN_DISC_OK)
    throw std::runtime_error(std::string("BOOT2 file not found on the disc: ") +
                             boot);
  std::vector<uint8_t> elf((size_t)f.size);
  uint64_t got = 0;
  if (f.size) got = pn_disc_pread(&od.d, &f, 0, elf.data(), f.size);
  if (got != f.size)
    throw std::runtime_error(std::string("BOOT2 file is truncated on the disc: ") +
                             boot);
  if (!looks_like_elf(elf.data(), elf.size()))
    throw std::runtime_error(std::string("BOOT2 target is not an ELF executable: ") +
                             boot + " (" + std::to_string(elf.size()) +
                             " bytes, bad magic)");
  load_elf_image(out, elf.data(), elf.size());
}

}  // namespace

std::string sha256_hex(const uint8_t* data, size_t len) {
  Sha256 s;
  s.update(data, len);
  return s.hex();
}

std::string human_size(uint64_t bytes) {
  char buf[32];
  if (bytes >= 1024ull * 1024 * 1024)
    snprintf(buf, sizeof buf, "%.2f GiB", double(bytes) / (1024.0 * 1024 * 1024));
  else if (bytes >= 1024ull * 1024)
    snprintf(buf, sizeof buf, "%.1f MiB", double(bytes) / (1024.0 * 1024));
  else if (bytes >= 1024)
    snprintf(buf, sizeof buf, "%.1f KiB", double(bytes) / 1024.0);
  else
    snprintf(buf, sizeof buf, "%u B", unsigned(bytes));
  return buf;
}

void Log::info(const char* fmt, ...) const {
  va_list ap; va_start(ap, fmt);
  std::fputs("[pn] ", stderr); std::vfprintf(stderr, fmt, ap); std::fputc('\n', stderr);
  va_end(ap);
}
void Log::warn(const char* fmt, ...) const {
  va_list ap; va_start(ap, fmt);
  std::fputs("[pn][warn] ", stderr); std::vfprintf(stderr, fmt, ap); std::fputc('\n', stderr);
  va_end(ap);
}
void Log::error(const char* fmt, ...) const {
  va_list ap; va_start(ap, fmt);
  std::fputs("[pn][ERROR] ", stderr); std::vfprintf(stderr, fmt, ap); std::fputc('\n', stderr);
  va_end(ap);
}
void Log::v(const char* fmt, ...) const {
  if (!verbose) return;
  va_list ap; va_start(ap, fmt);
  std::fputs("[pn][v] ", stderr); std::vfprintf(stderr, fmt, ap); std::fputc('\n', stderr);
  va_end(ap);
}

// --------------------------------------------------------------- ELF ------
// PS2 EE executables are big-endian ELF32 (EM_MIPS).
void load_elf_image(PnLoadedBinary& out, const uint8_t* data, size_t len) {
  if (!looks_like_elf(data, len))
    throw std::runtime_error("not an ELF image");
  if (data[4] == 2)
    throw std::runtime_error(
        "expected 32-bit ELF (EE); got 64-bit - host PC executables are not "
        "PS2 binaries");
  if (data[4] != 1)
    throw std::runtime_error("unknown ELF class (expected 32-bit EE)");
  if (data[5] != 2)
    throw std::runtime_error(
        "expected big-endian ELF (PS2 EE); got little-endian - possibly an "
        "IOP IRX module (R3000A, handled by the fallback core, not the EE "
        "recompiler)");
  uint16_t e_type = be16(data + 16);
  uint16_t e_machine = be16(data + 18);
  if (e_machine != 8)
    throw std::runtime_error("ELF is not MIPS (e_machine != EM_MIPS)");
  if (e_type != 2 && e_type != 0xFF00 && e_type != 1)
    Log::get().warn("unusual ELF type %u (PS2 EXEC expected)", e_type);
  out.entry = be32(data + 24);
  uint32_t phoff = be32(data + 28);
  uint16_t phentsize = be16(data + 42);
  uint16_t phnum = be16(data + 44);

  struct RawSeg { uint32_t off, va, filesz, memsz, flags; bool load; };
  std::vector<RawSeg> segs;
  for (uint16_t i = 0; i < phnum; i++) {
    const uint8_t* ph = data + phoff + i * phentsize;
    uint32_t type = be32(ph + 0);
    RawSeg s{be32(ph + 4), be32(ph + 8), be32(ph + 16), be32(ph + 20),
             be32(ph + 24), type == 1};
    segs.push_back(s);
  }
  for (auto& s : segs) {
    if (!s.load) continue;
    if (s.va >= kRamSize) {
      Log::get().warn("PT_LOAD outside 32MB RAM window: va=0x%08x", s.va);
      continue;
    }
    if (size_t(s.off) + s.filesz > len)
      throw std::runtime_error("truncated ELF segment");
    std::memcpy(out.ram.data() + (s.va & kRamMask), data + s.off, s.filesz);
    PnSegment seg;
    seg.va = s.va & kRamMask;
    seg.memsz = s.memsz;
    seg.exec = (s.flags & 1) != 0;
    seg.write = (s.flags & 2) != 0;
    out.segments.push_back(seg);
    Log::get().v("PT_LOAD va=0x%08x filesz=0x%x memsz=0x%x flags=%u",
                 s.va, s.filesz, s.memsz, s.flags);
  }
  if (out.segments.empty())
    throw std::runtime_error("ELF has no loadable segments");
  // executable range: union of X segments; fall back to segment containing entry
  for (auto& s : out.segments)
    if (s.exec) {
      uint32_t a = s.va, b = s.va + s.memsz;
      if (out.exec_end == 0 || a < out.exec_start) out.exec_start = std::min(out.exec_start, a);
      if (b > out.exec_end) out.exec_end = b;
      if (out.exec_start == 0 || a < out.exec_start) out.exec_start = a;
    }
  if (out.exec_end == 0)
    for (auto& s : out.segments)
      if (out.entry >= s.va && out.entry < s.va + s.memsz) {
        out.exec_start = s.va;
        out.exec_end = s.va + s.memsz;
      }
  if (out.exec_end == 0) throw std::runtime_error("no executable range found");
  out.exec_start &= kRamMask;
  out.exec_end &= kRamMask;
  // self-modifying-code possibility: W segment overlapping X segment
  for (auto& w : out.segments)
    for (auto& x : out.segments)
      if (x.exec && w.write &&
          w.va < x.va + x.memsz && x.va < w.va + w.memsz)
        out.smc_possible = true;
}

// ------------------------------------------------------------ loader -----
PnLoadedBinary load_binary(const std::string& path, const PnLoadOptions& opts) {
  PnLoadedBinary out;
  out.path = path;
  out.name = basename_of(path);
  out.file = read_whole_file(path);
  out.sha256 = sha256_hex(out.file.data(), out.file.size());
  out.ram.assign(kRamSize, 0);

  out.file = read_whole_file(path);
  out.sha256 = sha256_hex(out.file.data(), out.file.size());
  out.ram.assign(kRamSize, 0);

  if (has_ext(out.name, "cue")) {  // .cue sheets resolve to their data track
    std::string bin = resolve_cue(path, out.file);
    if (bin.empty())
      throw std::runtime_error("cue sheet has no FILE entry: " + path);
    out.file = read_whole_file(bin);
    out.sha256 = sha256_hex(out.file.data(), out.file.size());
    out.name = basename_of(bin);
    Log::get().info("cue sheet -> data track %s (%s)", out.name.c_str(),
                    human_size(out.file.size()).c_str());
  }

  const uint8_t* d = out.file.data();
  size_t n = out.file.size();
  bool gz = false;
  std::vector<uint8_t> gz_buf;
  if (looks_like_gzip(d, n)) {
    gz_buf = gunzip(d, n);
    d = gz_buf.data();
    n = gz_buf.size();
    gz = true;
    Log::get().info("gzip input: decompressed to %s",
                    human_size(n).c_str());
  }

  if (looks_like_elf(d, n)) {
    out.format = PnFormat::Elf;
    load_elf_image(out, d, n);
  } else {
    // disc image? (plain ISO9660 / raw 2352 dump / NRG with header)
    PnOpenedDisc od;  // stack instance: stable for the whole scope
    if (open_disc_core(od, d, n)) {
      out.format = PnFormat::Iso;
      fill_disc_info(out, od, gz);
      load_disc_boot_elf(out, od);
      if (od.layout == "raw2352") {
        out.disc_plain = normalize_2048(&od.d, od.units);
      } else if (gz && od.layout == "iso2048") {
        // the decompressed buffer already IS the normalized image
        out.disc_plain = std::move(gz_buf);
        gz_buf.clear();
      }
      Log::get().info(
          "disc: layout=%s%s volume='%s' units=%llu boot=%s",
          od.layout.c_str(), gz ? " (gz)" : "", od.d.volume_id,
          (unsigned long long)od.units, out.iso_boot_file.c_str());
    } else {
      // raw BIN memory image: research convention, loaded at opts.bin_base
      out.format = PnFormat::Bin;
      uint32_t base = opts.bin_base;
      if (n > kRamSize - base)
        throw std::runtime_error(
            "BIN image too large for RAM window (base 0x" +
            std::to_string(base) + ")");
      std::memcpy(out.ram.data() + base, d, n);
      out.entry = opts.bin_entry ? opts.bin_entry : base;
      PnSegment s{base, uint32_t(n), true, false};
      out.segments.push_back(s);
      out.exec_start = base;
      out.exec_end = base + uint32_t(n);
      Log::get().warn(
          "raw BIN input: assuming big-endian MIPS image at 0x%08x "
          "(entry 0x%08x)",
          base, out.entry);
    }
  }
  Log::get().info("loaded %s: format=%s entry=0x%08x exec=[0x%08x,0x%08x) "
                  "sha256=%s",
                  out.name.c_str(), format_name(out), out.entry,
                  out.exec_start, out.exec_end, out.sha256.c_str());
  return out;
}

// ------------------------------------------------------- disc inspection --
std::unique_ptr<PnOpenedDisc> open_disc(const std::string& path) {
  auto od = std::make_unique<PnOpenedDisc>();
  od->path = path;
  od->bytes = read_whole_file(path);

  std::string name = basename_of(path);
  if (has_ext(name, "cue")) {
    std::string bin = resolve_cue(path, od->bytes);
    if (bin.empty())
      throw std::runtime_error("cue sheet has no FILE entry: " + path);
    od->bytes = read_whole_file(bin);
    od->path = bin;
  }

  bool gz = false;
  const uint8_t* d = od->bytes.data();
  size_t n = od->bytes.size();
  std::vector<uint8_t> gz_buf;
  if (looks_like_gzip(d, n)) {
    gz_buf = gunzip(d, n);
    od->bytes = std::move(gz_buf);
    d = od->bytes.data();
    n = od->bytes.size();
    gz = true;
  }

  if (!open_disc_core(*od, d, n)) {
    if (looks_like_elf(d, n))
      throw std::runtime_error("input is an ELF executable, not a disc image");
    throw std::runtime_error(
        "not a recognized disc image (supported: plain ISO9660, .gz-compressed"
        " ISO, raw 2352-sector BIN/CUE/IMG/MDF, NRG with header; the first "
        "2048-byte PVD probe found no CD001 signature)");
  }
  od->gz = gz;
  return od;
}

void write_disc_2048(const PnLoadedBinary& bin, const std::string& path) {
  if (bin.format != PnFormat::Iso)
    throw std::runtime_error("write_disc_2048: input is not a disc image");
  std::string dir = dirname_of(path);
  if (dir != path && !dir.empty()) {
    // best-effort (matches the rest of the pipeline's mkdir usage)
    (void)mkdir(dir.c_str(), 0755);
  }
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) throw std::runtime_error("cannot write " + path);
  size_t wrote = 0;
  if (!bin.disc_plain.empty()) {
    wrote = std::fwrite(bin.disc_plain.data(), 1, bin.disc_plain.size(), f);
    if (wrote != bin.disc_plain.size()) {
      std::fclose(f);
      throw std::runtime_error("short write on " + path);
    }
  } else {
    uint64_t n = bin.disc.units * 2048;
    if (bin.disc.skip + n > bin.file.size()) {
      std::fclose(f);
      throw std::runtime_error("disc image truncated (metadata out of range)");
    }
    const uint8_t* base = bin.file.data() + bin.disc.skip;
    while (n) {
      size_t chunk = n > (1 << 20) ? (1 << 20) : (size_t)n;
      if (std::fwrite(base + wrote, 1, chunk, f) != chunk) {
        std::fclose(f);
        throw std::runtime_error("short write on " + path);
      }
      wrote += chunk;
      n -= chunk;
    }
  }
  std::fclose(f);
  Log::get().info("disc retained: %s (%s, %llu logical sectors)", path.c_str(),
                  bin.disc.layout.c_str(),
                  (unsigned long long)bin.disc.units);
}

}  // namespace pn
