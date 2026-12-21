/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pn-hybrid disc layer (portable freestanding C).
 *
 * The canonical ISO9660 implementation shared by every consumer:
 *   - the host CLI (binary loading: ELF extraction from a disc image)
 *   - the recompiler pipeline (disc retention / normalization on packaging)
 *   - the Android runtime (pnrt_install_disc + fallback-core VFS seam)
 *   - the bare-metal native executable (linked, unused unless installed)
 *
 * Supported physical layouts (all normalized to 2048-byte logical sectors):
 *   PN_DISC_MODE_2048  plain ISO9660 (also the NRG-with-header case: the
 *                      host skips the header before installing the source)
 *   PN_DISC_MODE_RAW   raw 2352-byte sector dumps (.bin/.cue, .img, .mdf):
 *                      Mode1 (user data at +16) and Mode2/Form1 (+24),
 *                      detected per sector; dumps with or without the
 *                      150-sector pregap are auto-probed at open time.
 *
 * No libc, no allocation: every buffer is caller-provided. The walk/iter
 * entry points use ~2.5 KB of stack per nesting level and are intended for
 * hosted (Android/CLI) use, not for the bare-metal driver.
 */
#ifndef PN_DISC_H
#define PN_DISC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PN_DISC_SECTOR 2048u
#define PN_DISC_RAW_SECTOR 2352u
#define PN_DISC_MAX_EXTENTS 8u

/* error codes */
#define PN_DISC_OK        0
#define PN_DISC_ERR_IO    (-1)
#define PN_DISC_ERR_NOT_ISO (-2)
#define PN_DISC_ERR_NO_CNF (-3)
#define PN_DISC_ERR_NOENT (-4)
#define PN_DISC_ERR_SMALL (-5)

enum { PN_DISC_MODE_2048 = 0, PN_DISC_MODE_RAW = 1 };

/* Sector source contract. `unit` counts stored units of the image:
 *   MODE_2048: unit index == LBA (host already skipped any NRG header)
 *   MODE_RAW : unit index counts raw 2352-byte sectors from the start of
 *              the dump; the LBA mapping uses the detected pregap.
 * Must fill PN_DISC_SECTOR (2048 mode) or PN_DISC_RAW_SECTOR (raw mode)
 * bytes and return 0, or nonzero when past the end of the image. */
typedef int (*pn_disc_read_fn)(void* ctx, uint64_t unit, uint8_t* buf);

typedef struct pn_disc_extent {
  uint32_t lba;
  uint32_t len; /* bytes contributed by this extent */
} pn_disc_extent;

/* ISO9660 directory-record flags: bit1 = directory, bit7 = multi-extent. */
#define PN_DISC_F_DIR 0x02u
#define PN_DISC_F_MEXT 0x80u

typedef struct pn_disc_file {
  uint32_t n_extents;
  pn_disc_extent extents[PN_DISC_MAX_EXTENTS];
  uint64_t size;
  uint32_t flags;
} pn_disc_file;

typedef struct pn_disc {
  pn_disc_read_fn read;
  void* ctx;
  uint32_t mode; /* PN_DISC_MODE_* */
  uint32_t pregap; /* raw mode: 1 = dump includes 150 pregap sectors */
  uint64_t units; /* stored units in the source (0 = unknown) */
  uint32_t root_lba, root_len;
  char volume_id[33]; /* NUL-terminated, space-padded stripped */
} pn_disc;

/* Probe the PVD at LBA 16 and adopt the source. In raw mode both pregap
 * settings are tried; the one that yields a valid PVD wins. Returns
 * PN_DISC_OK or PN_DISC_ERR_*. */
int pn_disc_open(pn_disc* d, pn_disc_read_fn read, void* ctx, uint32_t mode,
                 uint32_t pregap, uint64_t units);

/* UBD/UDF-only diagnostic helper: 1 when sectors 16..18 carry ECMA-167
 * descriptors (BEA01/NSR02/NSR03/TEA01) and thus no ISO9660 PVD exists.
 * Call only after pn_disc_open failed with NOT_ISO. */
int pn_disc_udf_only(pn_disc_read_fn read, void* ctx, uint32_t mode,
                     uint32_t pregap);

/* Path lookup ("cdrom0:\DIR\FILE.EXT;1", "system.cnf", "/BOOT.ELF" all
 * fine). Case- and version-insensitive; multi-extent files aggregated.
 * Works for directories too (PN_DISC_F_DIR set in out->flags). */
int pn_disc_lookup(pn_disc* d, const char* path, pn_disc_file* out);

/* Read a whole file into buf (cap >= size). out_len (nullable) = size. */
int pn_disc_read_file(pn_disc* d, const pn_disc_file* f, uint8_t* buf,
                      uint64_t cap, uint64_t* out_len);

/* Partial read: up to cap bytes at file offset `off`; returns bytes read. */
uint64_t pn_disc_pread(pn_disc* d, const pn_disc_file* f, uint64_t off,
                       uint8_t* buf, uint64_t cap);

/* Read exactly one logical sector (raw-mode staging included). */
int pn_disc_read_sector(pn_disc* d, uint32_t lba, uint8_t* buf2048);

typedef int (*pn_disc_visit_fn)(void* user, const char* dir_path,
                                const char* name, const pn_disc_file* f);

/* Iterate the direct entries of a directory (found via pn_disc_lookup).
 * `dir_path` is passed back to the visitor unchanged (display hint).
 * A nonzero return from `visit` stops iteration and is propagated. */
int pn_disc_iter_dir(pn_disc* d, const pn_disc_file* dir,
                     const char* dir_path, pn_disc_visit_fn visit,
                     void* user);

/* Recursive walk below `path` ("" or "\\" = root). `visit` receives every
 * entry of every directory, `dir_path` being the containing directory. */
int pn_disc_walk(pn_disc* d, const char* path, pn_disc_visit_fn visit,
                 void* user);

/* SYSTEM.CNF boot chain. Reads SYSTEM.CNF, parses BOOT2 (PS2 EE) or BOOT
 * (PS1). Results:
 *   PN_DISC_OK       -> out_boot filled with the BOOT2 value (EE executable)
 *   1 (PS1)         -> only BOOT= present: out_boot filled, PS1 disc
 *   PN_DISC_ERR_NO_CNF -> no SYSTEM.CNF at the root
 *   PN_DISC_ERR_NOT_ISO -> passthrough from lookup */
#define PN_DISC_BOOT_PS1 1
int pn_disc_boot(pn_disc* d, char* out_boot, uint32_t cap);

/* ---- runtime-installed disc singleton (Android APK / adapters) --------
 * Installs a plain 2048-byte ISO9660 image (the normalized copy produced
 * by `pnrecomp package`, or any user-supplied ISO). The image must outlive
 * the installation (caller keeps the mapping/allocation). */
int pnrt_install_disc(const uint8_t* iso2048_bytes, uint64_t len);
int pnrt_disc_present(void);
const pn_disc* pnrt_disc_get(void);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* PN_DISC_H */
