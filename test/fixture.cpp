// SPDX-License-Identifier: GPL-3.0-or-later
#include "fixture.hpp"

#include <cstring>

#include <zlib.h>

extern "C" {
#include "pnrt/pn_isa.h"
}

namespace pntest {

namespace {
inline void op32(std::vector<uint8_t>& v, size_t off, uint32_t x) {
  v[off]     = uint8_t(x >> 24);
  v[off + 1] = uint8_t(x >> 16);
  v[off + 2] = uint8_t(x >> 8);
  v[off + 3] = uint8_t(x);
}
inline void op16(std::vector<uint8_t>& v, size_t off, uint16_t x) {
  v[off]     = uint8_t(x >> 8);
  v[off + 1] = uint8_t(x);
}
}  // namespace

const uint32_t kBaseText = 0x00100000;
const uint32_t kBaseData = 0x00110000;
static uint32_t g_sub1 = 0;

// ------------------------------------------------------------- helpers ---
struct Prog {
  std::vector<uint32_t> w;
  size_t here() const { return w.size(); }
  uint32_t addr(size_t i) const { return kBaseText + uint32_t(i) * 4; }
  void emit(uint32_t raw) { w.push_back(raw); }
  void patch_bne(size_t at, size_t target) {
    int32_t off = int32_t(target) - int32_t(at + 1);
    uint32_t rs = (w[at] >> 21) & 31, rt = (w[at] >> 16) & 31;
    w[at] = pn_enc_i(0x05, rs, rt, (uint32_t)off & 0xFFFF);
  }
  void patch_beq(size_t at, size_t target) {
    int32_t off = int32_t(target) - int32_t(at + 1);
    uint32_t rs = (w[at] >> 21) & 31, rt = (w[at] >> 16) & 31;
    w[at] = pn_enc_i(0x04, rs, rt, (uint32_t)off & 0xFFFF);
  }
};

// register usage plan (checksum in r2):
//  r3=i/movz, r4=n/movn, r5=likely-nullify probe, r6=data base,
//  r7=0x1234, r8=sw/lw + SQ/LQ source, r9=-2, r10=lbu, r11=lb,
//  r12=lhu, r13=lh, r14/r15=LQ result, r16=12345, r17=100,
//  r18=mflo(mult), r19=mfhi, r20=div lo, r21=div hi, r22=divu lo,
//  r23=0x80000000 pattern, r24=sra, r25=srl, r26=sll, r27=shift amt,
//  r28=jalr target ptr, r29=srlv, r30=mailbox ptr, r31=link, r1=sub1 marker
std::vector<uint32_t> program_native() {
  Prog p;
  p.emit(asm_addiu(2, 0, 0));
  p.emit(asm_addiu(3, 0, 1));
  p.emit(asm_addiu(4, 0, 20));
  size_t loop = p.here();
  p.emit(asm_addu(2, 2, 3));
  p.emit(asm_addiu(3, 3, 1));
  p.emit(asm_slt(5, 3, 4));
  size_t bne_at = p.here();
  p.emit(asm_bne(5, 0, 0));       // patched
  p.emit(asm_nop());               // delay
  // r2 = 210
  p.emit(asm_lui(6, 0x0011));
  p.emit(asm_addiu(7, 0, 0x1234));
  p.emit(asm_sw(7, 6, 0));
  p.emit(asm_lw(8, 6, 0));         // 0x1234
  p.emit(asm_addiu(9, 0, (uint16_t)-2));
  p.emit(asm_sb(9, 6, 8));
  p.emit(asm_lbu(10, 6, 8));       // 0xFE
  p.emit(asm_lb(11, 6, 8));        // -2
  p.emit(asm_sh(9, 6, 10));
  p.emit(asm_lhu(12, 6, 10));      // 0xFFFE
  p.emit(asm_lh(13, 6, 10));        // -2
  p.emit(asm_sq(8, 6, 0x10));      // [r8,r9]
  p.emit(asm_lq(14, 6, 0x10));     // r14=r8, r15=r9
  // mult/div/hi/lo
  p.emit(asm_addiu(16, 0, 12345));
  p.emit(asm_addiu(17, 0, 100));
  p.emit(asm_mult(16, 17));        // lo=1234500
  p.emit(asm_mflo(18));
  p.emit(asm_multu(16, 17));
  p.emit(asm_mfhi(19));            // 0
  p.emit(asm_mthi(16));
  p.emit(asm_mfhi(19));            // 12345
  p.emit(asm_div(16, 17));         // lo=123 hi=45
  p.emit(asm_mflo(20));
  p.emit(asm_mfhi(21));
  p.emit(asm_divu(16, 17));
  p.emit(asm_mflo(22));            // 123
  p.emit(asm_mtlo(16));            // touch MTLO
  p.emit(asm_addiu(23, 0, 0));     // clear r23 first (touched via mtlo side)
  // shifts
  p.emit(asm_lui(23, 0x8000));     // 0xFFFFFFFF80000000
  p.emit(asm_sra(24, 23, 4));
  p.emit(asm_srl(25, 23, 28));
  p.emit(asm_sll(26, 23, 1));
  p.emit(asm_addiu(27, 0, 8));
  p.emit(asm_sllv(28, 23, 27));
  p.emit(asm_srlv(29, 23, 27));
  p.emit(asm_srav(30, 23, 27));
  // store srav result via a spare reg before r30 is reused as mailbox ptr
  p.emit(asm_addiu(31, 0, 0));     // clear r31 pre-calls
  p.emit(asm_movn(31, 30, 23));    // r31 = srav result (r23 != 0)
  // movz / movn
  p.emit(asm_movz(3, 16, 0));      // r3 = 12345
  p.emit(asm_movn(4, 16, 16));     // r4 = 12345
  // jal / jr
  size_t jal_at = p.here();
  p.emit(asm_jal(0));              // patched with sub1 addr
  p.emit(asm_nop());
  // jalr
  size_t lui28_at = p.here();
  p.emit(asm_lui(28, 0x0010));    // patched: high half of sub1
  size_t ori28_at = p.here();
  p.emit(asm_ori(28, 28, 0));     // patched: low half of sub1
  p.emit(asm_jalr(31, 28));
  p.emit(asm_nop());
  // branch-likely
  p.emit(asm_beq_l(0, 0, 1));      // taken: delay executes
  p.emit(asm_addiu(5, 0, 111));
  p.emit(asm_bne_l(5, 0, 1));      // taken (111 != 0)
  p.emit(asm_addiu(5, 0, 222));
  p.emit(asm_bne_l(0, 0, 1));      // NOT taken: delay nullified
  p.emit(asm_addiu(5, 0, 999));    // must not execute
  // combine (r1 marker from sub1, r31 srav result)
  p.emit(asm_xor(2, 2, 8));
  p.emit(asm_xor(2, 2, 10));
  p.emit(asm_xor(2, 2, 11));
  p.emit(asm_xor(2, 2, 12));
  p.emit(asm_xor(2, 2, 13));
  p.emit(asm_xor(2, 2, 14));
  p.emit(asm_xor(2, 2, 15));
  p.emit(asm_xor(2, 2, 18));
  p.emit(asm_xor(2, 2, 19));
  p.emit(asm_xor(2, 2, 20));
  p.emit(asm_xor(2, 2, 21));
  p.emit(asm_xor(2, 2, 22));
  p.emit(asm_xor(2, 2, 24));
  p.emit(asm_xor(2, 2, 25));
  p.emit(asm_xor(2, 2, 26));
  p.emit(asm_xor(2, 2, 28));
  p.emit(asm_xor(2, 2, 29));
  p.emit(asm_xor(2, 2, 30));       // srav result
  p.emit(asm_xor(2, 2, 3));
  p.emit(asm_xor(2, 2, 4));
  p.emit(asm_xor(2, 2, 5));        // 222 if nullification worked
  p.emit(asm_xor(2, 2, 31));       // srav via movn
  p.emit(asm_xor(2, 2, 1));        // sub1 marker
  p.emit(asm_nor(2, 2, 0));        // ~cs
  p.emit(asm_nor(2, 2, 0));        // ~~cs
  // mailbox + halt
  p.emit(asm_lui(30, 0x7000));
  p.emit(asm_sw(2, 30, 0));
  p.emit(asm_sw(0, 30, 4));
  p.emit(asm_beq(0, 0, -1));       // halt loop
  p.emit(asm_nop());
  size_t sub1 = p.here();
  g_sub1 = p.addr(sub1);
  p.emit(asm_addiu(1, 0, 0x0C0DE));
  p.emit(asm_jr(31));
  p.emit(asm_nop());

  p.patch_bne(bne_at, loop);
  p.w[jal_at] = asm_jal(p.addr(sub1));
  p.w[lui28_at] = asm_lui(28, (p.addr(sub1) >> 16) & 0xFFFF);
  p.w[ori28_at] = asm_ori(28, 28, p.addr(sub1) & 0xFFFF);
  return p.w;
}

std::vector<uint32_t> program_hybrid() {
  Prog p;
  p.emit(asm_addiu(2, 0, 1000));
  p.emit(asm_lui(3, 0x0011));
  p.emit(asm_lwc1(0, 3, 0));       // f0 = 2.5      (InterpOnly)
  p.emit(asm_lwc1(4, 3, 4));       // f4 = 4.0
  p.emit(asm_add_s(2, 0, 4));      // f2 = 6.5
  p.emit(asm_div_s(2, 2, 4));      // f2 = 1.625
  p.emit(asm_mfc1(5, 2));          // r5 = 0x3FD00000
  p.emit(asm_swc1(2, 3, 8));       // data+8
  p.emit(asm_lw(6, 3, 8));         // native LW reads it back
  p.emit(asm_addu(7, 5, 6));
  p.emit(asm_addu(8, 7, 2));
  p.emit(asm_lui(30, 0x7000));
  p.emit(asm_sw(8, 30, 0));
  p.emit(asm_sw(0, 30, 4));
  p.emit(asm_beq(0, 0, -1));
  p.emit(asm_nop());
  return p.w;
}

std::vector<uint8_t> data_native() { return std::vector<uint8_t>(32, 0); }

std::vector<uint8_t> data_hybrid() {
  std::vector<uint8_t> d;
  d.reserve(16);
  put32(d, 0x40200000);  // 2.5f
  put32(d, 0x40800000);  // 4.0f
  put32(d, 0);           // SWC1 slot
  put32(d, 0);           // LW slot
  return d;
}

// ----------------------------------------------------------------- ELF ----
std::vector<uint8_t> build_elf(const std::vector<uint32_t>& text,
                               const std::vector<uint8_t>& data,
                               uint32_t entry) {
  const size_t ehdr = 52, phnum = 2, phentsize = 32;
  const size_t phoff = ehdr;
  const size_t text_off = ehdr + phnum * phentsize;
  const size_t data_off = text_off + text.size() * 4;
  std::vector<uint8_t> e(data_off + data.size(), 0);
  const uint8_t ident[16] = {0x7F, 'E', 'L', 'F', 1, 2, 1, 0,
                             0, 0, 0, 0, 0, 0, 0, 0};
  memcpy(e.data(), ident, 16);
  op16(e,  16, 2);         // ET_EXEC
  op16(e,  18, 8);         // EM_MIPS
  op32(e,  20, 1);         // EV_CURRENT
  op32(e,  24, entry);
  op32(e,  28, phoff);
  op32(e,  36, 0x20921005);  // MIPS III flags (informational)
  op16(e,  40, ehdr);
  op16(e,  42, phentsize);
  op16(e,  44, phnum);
  auto ph = [&](size_t i, uint32_t type, uint32_t off, uint32_t va,
                uint32_t filesz, uint32_t flags) {
    size_t o = phoff + i * phentsize;
    op32(e,  o + 0, type);
    op32(e,  o + 4, off);
    op32(e,  o + 8, va);
    op32(e,  o + 12, va);
    op32(e,  o + 16, filesz);
    op32(e,  o + 20, filesz);
    op32(e,  o + 24, flags);
    op32(e,  o + 28, 16);
  };
  ph(0, 1, uint32_t(text_off), kBaseText, text.size() * 4, 5);  // R+X
  ph(1, 1, uint32_t(data_off), kBaseData, data.size(), 6);      // R+W
  for (size_t i = 0; i < text.size(); i++) op32(e,  text_off + i * 4, text[i]);
  memcpy(e.data() + data_off, data.data(), data.size());
  return e;
}

// ----------------------------------------------------------------- ISO ----
namespace {
void put16le(std::vector<uint8_t>& v, uint16_t x) {
  v.push_back(uint8_t(x));
  v.push_back(uint8_t(x >> 8));
}
void put32le(std::vector<uint8_t>& v, uint32_t x) {
  v.push_back(uint8_t(x));
  v.push_back(uint8_t(x >> 8));
  v.push_back(uint8_t(x >> 16));
  v.push_back(uint8_t(x >> 24));
}
}  // namespace

// shared ISO9660 directory-record writer (grows `out`)
static void iso_dir_rec(std::vector<uint8_t>& out, uint32_t lba, uint32_t len,
                        bool is_dir, const std::string& name,
                        uint8_t flags = 0) {
  size_t start = out.size();
  out.push_back(0);                       // +0 record length
  out.push_back(0);                       // +1 extended attribute length
  put32le(out, lba);                      // +2 LE extent lba
  put32le(out, lba);                      // +6 (BE ignored by the reader)
  put32le(out, len);                      // +10 LE data length
  put32le(out, len);                      // +14 (BE ignored)
  out.insert(out.end(), 7, 0);            // +18 recording time
  out.push_back(is_dir ? 2 : flags);       // +25 flags
  out.push_back(0);                       // +26 unit size
  out.push_back(0);                       // +27 interleave
  put16le(out, 1);                        // +28 volume seq (LE)
  put16le(out, 1);                        // +30 (BE)
  out.push_back(uint8_t(name.size()));    // +32 name length
  out.insert(out.end(), name.begin(), name.end());
  if ((out.size() - start) % 2) out.push_back(0);
  out[start] = uint8_t(out.size() - start);
}

static std::vector<uint8_t> iso_with_cnf(const std::vector<uint8_t>& elf,
                                         const std::string& cnf) {
  const size_t kSector = 2048;
  const size_t kRootLba = 18, kCnfLba = 19, kElfLba = 20;
  const size_t elf_sectors = (elf.size() + kSector - 1) / kSector;
  std::vector<uint8_t> img((kElfLba + elf_sectors) * kSector, 0);
  auto sector = [&](size_t lba) { return img.data() + lba * kSector; };

  std::vector<uint8_t> root;
  iso_dir_rec(root, kRootLba, 512, true, std::string(1, char(0)));
  iso_dir_rec(root, kRootLba, 512, true, std::string(1, char(1)));
  iso_dir_rec(root, kCnfLba, uint32_t(cnf.size()), false, "SYSTEM.CNF;1");
  iso_dir_rec(root, kElfLba, uint32_t(elf.size()), false, "BOOT.ELF;1");
  memcpy(sector(kRootLba), root.data(), root.size());

  memcpy(sector(kCnfLba), cnf.data(), cnf.size());
  memcpy(sector(kElfLba), elf.data(), elf.size());

  uint8_t* pvd = sector(16);
  pvd[0] = 1;
  memcpy(pvd + 1, "CD001", 5);
  pvd[6] = 1;
  std::vector<uint8_t> rootrec;
  iso_dir_rec(rootrec, kRootLba, 512, true, std::string(1, char(0)));
  memcpy(pvd + 156, rootrec.data(), rootrec.size());

  uint8_t* term = sector(17);
  term[0] = 255;
  memcpy(term + 1, "CD001", 5);
  term[6] = 1;
  return img;
}

std::vector<uint8_t> build_iso(const std::vector<uint8_t>& elf) {
  return iso_with_cnf(elf, "BOOT2 = cdrom0:\\BOOT.ELF;1\nVER = 1.00\n");
}

std::vector<uint8_t> build_iso_multi(const std::vector<uint8_t>& elf) {
  // SYSTEM.CNF stored as two extents (a multi-extent record chain: the
  // first record carries the multi-extent flag, both share the name).
  const size_t kSector = 2048;
  const size_t kRootLba = 18, kCnf1Lba = 19, kCnf2Lba = 20, kElfLba = 21;
  const std::string cnf = "BOOT2 = cdrom0:\\BOOT.ELF;1\nVER = 1.00\n";
  const size_t split = 20;  // first extent bytes
  const size_t elf_sectors = (elf.size() + kSector - 1) / kSector;
  std::vector<uint8_t> img((kElfLba + elf_sectors) * kSector, 0);
  auto sector = [&](size_t lba) { return img.data() + lba * kSector; };

  std::vector<uint8_t> root;
  iso_dir_rec(root, kRootLba, 512, true, std::string(1, char(0)));
  iso_dir_rec(root, kRootLba, 512, true, std::string(1, char(1)));
  iso_dir_rec(root, kCnf1Lba, uint32_t(split), false, "SYSTEM.CNF;1", 0x80);
  iso_dir_rec(root, kCnf2Lba, uint32_t(cnf.size() - split), false,
              "SYSTEM.CNF;1");
  iso_dir_rec(root, kElfLba, uint32_t(elf.size()), false, "BOOT.ELF;1");
  memcpy(sector(kRootLba), root.data(), root.size());

  memcpy(sector(kCnf1Lba), cnf.data(), split);
  memcpy(sector(kCnf2Lba), cnf.data() + split, cnf.size() - split);
  memcpy(sector(kElfLba), elf.data(), elf.size());

  uint8_t* pvd = sector(16);
  pvd[0] = 1;
  memcpy(pvd + 1, "CD001", 5);
  pvd[6] = 1;
  std::vector<uint8_t> rootrec;
  iso_dir_rec(rootrec, kRootLba, 512, true, std::string(1, char(0)));
  memcpy(pvd + 156, rootrec.data(), rootrec.size());

  uint8_t* term = sector(17);
  term[0] = 255;
  memcpy(term + 1, "CD001", 5);
  term[6] = 1;
  return img;
}

std::vector<uint8_t> build_ps1_iso() {
  const size_t kSector = 2048;
  std::vector<uint8_t> dummy(56, 0);  // a PS1 EXE has no ELF magic
  auto img = iso_with_cnf(dummy, "BOOT = cdrom0:\\SLUS_123.45;1\n");
  (void)kSector;
  return img;
}

std::vector<uint8_t> build_udf_only() {
  const size_t kSector = 2048;
  std::vector<uint8_t> img(40 * kSector, 0);
  auto desc = [&](size_t lba, const char* sig) {
    uint8_t* p = img.data() + lba * kSector;
    p[0] = 0;  // VSD type: not an ISO9660 descriptor
    memcpy(p + 1, sig, 5);
    p[6] = 1;
  };
  desc(16, "BEA01");
  desc(17, "NSR02");
  desc(18, "TEA01");
  return img;
}

std::vector<uint8_t> wrap_raw2352(const std::vector<uint8_t>& iso, int mode,
                                  bool with_pregap) {
  const size_t kSector = 2048;
  const size_t units = iso.size() / kSector;
  const size_t pregap = with_pregap ? 150 : 0;
  std::vector<uint8_t> raw((units + pregap) * 2352, 0);
  for (size_t u = 0; u < units; u++) {
    uint8_t* s = raw.data() + (pregap + u) * 2352;
    static const uint8_t kSync[12] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                     0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
    memcpy(s, kSync, 12);
    s[15] = uint8_t(mode);  // mode byte (1 = Mode1, 2 = Mode2/Form1)
    memcpy(s + (mode == 1 ? 16 : 24), iso.data() + u * kSector, kSector);
  }
  return raw;
}

std::vector<uint8_t> wrap_gzip(const std::vector<uint8_t>& bytes) {
  std::vector<uint8_t> out;
  out.reserve(bytes.size() / 2 + 64);
  uint32_t crc = (uint32_t)crc32(0, bytes.data(), (uInt)bytes.size());
  // gzip header: magic, deflate, no flags, mtime 0, XFL 0, OS 255
  static const uint8_t kHdr[10] = {0x1F, 0x8B, 0x08, 0x00, 0, 0, 0, 0, 0, 255};
  out.insert(out.end(), kHdr, kHdr + 10);
  z_stream zs = {};
  if (deflateInit2(&zs, 6, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
    return {};
  zs.next_in = const_cast<Bytef*>(bytes.data());
  zs.avail_in = (uInt)bytes.size();
  uint8_t buf[1 << 16];
  do {
    zs.next_out = buf;
    zs.avail_out = sizeof buf;
    if (deflate(&zs, Z_FINISH) == Z_STREAM_ERROR) { deflateEnd(&zs); return {}; }
    out.insert(out.end(), buf, buf + (sizeof buf - zs.avail_out));
  } while (zs.avail_out == 0);
  deflateEnd(&zs);
  uint32_t tr[2] = {crc, (uint32_t)(bytes.size() & 0xFFFFFFFFu)};
  for (int i = 0; i < 4; i++) out.push_back(uint8_t(tr[0] >> (8 * i)));
  for (int i = 0; i < 4; i++) out.push_back(uint8_t(tr[1] >> (8 * i)));
  return out;
}

std::vector<uint8_t> wrap_nrg_header(const std::vector<uint8_t>& iso) {
  std::vector<uint8_t> out(614400, 0);  // NRG1-style 300 KiB header
  out.insert(out.end(), iso.begin(), iso.end());
  return out;
}

}  // namespace pntest
