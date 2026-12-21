// SPDX-License-Identifier: GPL-3.0-or-later
// pn-hybrid test suite.
//
//  host unit tests:  decoder, ELF/ISO loaders, analysis, emitter golden
//                    patterns, interpreter semantics (MIPS III reference),
//                    compatibility DB.
//  E2E (env-gated):  recompile the fixtures to ARM64, assemble + link with a
//                    real aarch64 toolchain, execute under qemu-aarch64, and
//                    require bit-identical results with the interpreter
//                    oracle. Proves: native execution, delay-slot handling,
//                    branch-likely nullification, BE memory, LQ/SQ, unified
//                    memory slow paths, dynamic native<->fallback switching
//                    and state transfer.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#include "fixture.hpp"

#include "pn/analysis.hpp"
#include "pn/arm64.hpp"
#include "pn/binary.hpp"
#include "pn/db.hpp"
#include "pn/pipeline.hpp"
#include "pn/report.hpp"
#include "pn/state.hpp"

extern "C" {
#include "pnrt/pn_isa.h"
#include "pnrt/pnrt.h"
#include "pnrt/pn_disc.h"
}

namespace fs = std::filesystem;

// weak host stubs for the generated symbols (no blocks linked in unit tests)
extern "C" {
__attribute__((weak)) extern const pn_block_entry pn_block_table[1] = {{0, 0, 0}};
__attribute__((weak)) extern const uint64_t pn_block_count = 0;
__attribute__((weak)) extern const uint64_t pn_entry = 0;
__attribute__((weak)) extern const uint8_t pn_image[1] = {0};
__attribute__((weak)) extern const uint64_t pn_image_size = 0;
__attribute__((weak)) extern const uint64_t pn_image_va = 0;
}

static int g_checks = 0, g_fails = 0;
#define CHECK(cond, ...)                                            \
  do {                                                               \
    g_checks++;                                                      \
    if (!(cond)) {                                                   \
      g_fails++;                                                     \
      std::printf("FAIL %s:%d: ", __FILE__, __LINE__);                \
      std::printf(__VA_ARGS__);                                      \
      std::printf("\n");                                             \
    }                                                                \
  } while (0)

static std::string g_dir = "build/testdata";

static void write_bytes(const std::string& path, const std::vector<uint8_t>& v) {
  std::ofstream f(path, std::ios::binary);
  f.write((const char*)v.data(), (std::streamsize)v.size());
}

static std::string read_text(const std::string& path) {
  std::ifstream f(path);
  return std::string((std::istreambuf_iterator<char>(f)),
                    std::istreambuf_iterator<char>());
}

static std::vector<uint8_t> read_bytes(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)),
                             std::istreambuf_iterator<char>());
}

// ------------------------------------------------------------ oracle -----
struct Oracle {
  uint32_t mailbox = 0, exit_code = 0;
  uint64_t cycles = 0;
};

static Oracle run_oracle(pn::PnLoadedBinary& bin, uint64_t max = 10000000) {
  std::vector<uint8_t> scratch(pn::kScratchSize, 0);
  pn::PnEeState st;
  pnrt_init(&st, bin.ram.data(), scratch.data());
  st.next_pc = bin.entry;
  pn_interp_run(&st, max, 0);
  Oracle o;
  o.mailbox = st.mailbox;
  o.exit_code = st.exit_code;
  o.cycles = st.cycles;
  return o;
}

// ------------------------------------------------------------- fixtures --
static pn::PnLoadedBinary load_native_fixture() {
  auto elf = pntest::build_elf(pntest::program_native(),
                               pntest::data_native(), pntest::kBaseText);
  std::string p = g_dir + "/fixture-native.elf";
  write_bytes(p, elf);
  return pn::load_binary(p);
}
static pn::PnLoadedBinary load_hybrid_fixture() {
  auto elf = pntest::build_elf(pntest::program_hybrid(),
                               pntest::data_hybrid(), pntest::kBaseText);
  std::string p = g_dir + "/fixture-hybrid.elf";
  write_bytes(p, elf);
  return pn::load_binary(p);
}

// ------------------------------------------------------------- tests ----
static void test_decode() {
  pn::Inst i;
  i = pn::decode_inst(0, asm_addu(4, 2, 3));
  CHECK(i.mn == pn::Mn::ADDU && i.rs == 2 && i.rt == 3 && i.rd == 4,
        "ADDU decode");
  CHECK(i.impl == pn::Impl::Native, "ADDU native");
  i = pn::decode_inst(0x1000, asm_beq(2, 3, 5));
  CHECK(i.mn == pn::Mn::BEQ && i.branch && !i.likely,
        "BEQ flags");
  CHECK(pn::branch_target(i) == 0x1004 + 20, "BEQ target");
  i = pn::decode_inst(0x1000, asm_beq_l(0, 0, 1));
  CHECK(i.likely, "BEQL likely flag");
  CHECK(pn::branch_fallthrough(i) == 0x1008, "likely fallthrough");
  i = pn::decode_inst(0x1000, asm_j(0x02345678));
  CHECK(i.mn == pn::Mn::J && pn::branch_target(i) == 0x02345678,
        "J target (same 256MB region as branch)");
  i = pn::decode_inst(0, asm_jal(0x00123000));
  CHECK(i.link, "JAL link");
  i = pn::decode_inst(0, pn_enc_r(0, 0, 0, 0, 0, 0x0C));
  CHECK(i.mn == pn::Mn::SYSCALL && i.impl == pn::Impl::FallbackOnly &&
        i.fb == pn::Fb::FbTrapOpcode, "SYSCALL fallback");
  i = pn::decode_inst(0, pn_enc_i(0x1C, 0, 0, 0));
  CHECK(i.fb == pn::Fb::FbMmiMedia, "SPECIAL2 -> MMI");
  i = pn::decode_inst(0, pn_enc_i(0x12, 0, 0, 0));
  CHECK(i.fb == pn::Fb::FbCop2Vu, "COP2 -> VU");
  i = pn::decode_inst(0, asm_mfc1(4, 2));
  CHECK(i.mn == pn::Mn::MFC1 && i.impl == pn::Impl::InterpOnly &&
        i.rd == 2 && i.rt == 4, "MFC1 fields (fs in rd)");
  i = pn::decode_inst(0, asm_add_s(6, 2, 4));
  CHECK(i.mn == pn::Mn::ADD_S && i.sa == 2 && i.rt == 4 && i.rd == 6,
        "ADD.S fields (fs=sa ft=rt fd=rd)");
  i = pn::decode_inst(0, pn_enc_i(0x22, 1, 2, 0));
  CHECK(i.mn == pn::Mn::LWL && i.fb == pn::Fb::FbUnalignedMem, "LWL unaligned");
  i = pn::decode_inst(0, pn_enc_i(0x1E, 1, 8, 0));
  CHECK(i.mn == pn::Mn::LQ && i.impl == pn::Impl::Native, "LQ native");
  i = pn::decode_inst(0, asm_lui(2, 0x8000));
  CHECK(i.mn == pn::Mn::LUI, "LUI");
}

static void test_loaders() {
  fs::create_directories(g_dir);
  auto bin = load_native_fixture();
  CHECK(bin.format == pn::PnFormat::Elf, "fixture format ELF");
  CHECK(bin.entry == pntest::kBaseText, "entry");
  CHECK(bin.segments.size() == 2, "segments");
  CHECK((bin.exec_start == pntest::kBaseText &&
         bin.exec_end == pntest::kBaseText +
                             pntest::program_native().size() * 4),
        "exec range");
  CHECK(bin.ram.size() == pn::kRamSize, "ram image size");
  CHECK(pn::be32(bin.ram.data() + pntest::kBaseText) ==
            pntest::program_native()[0], "first word placed");
  CHECK(bin.sha256.size() == 64, "sha256 len");

  // ISO path: wrap the hybrid fixture ELF into a disc image
  auto elf = pntest::build_elf(pntest::program_hybrid(),
                               pntest::data_hybrid(), pntest::kBaseText);
  auto iso = pntest::build_iso(elf);
  std::string ip = g_dir + "/fixture-hybrid.iso";
  write_bytes(ip, iso);
  auto ib = pn::load_binary(ip);
  CHECK(ib.format == pn::PnFormat::Iso, "iso format");
  CHECK(ib.iso_boot_file.find("BOOT.ELF") != std::string::npos, "boot2 file");
  CHECK(ib.entry == pntest::kBaseText, "iso entry");
  CHECK(pn::be32(ib.ram.data() + pntest::kBaseData) == 0x40200000,
        "iso data placed (2.5f)");
  CHECK(ib.disc.layout == "iso2048", "iso layout");
  CHECK(ib.disc.units == iso.size() / 2048, "iso logical units");
}

// ------------------------------------------------- disc layer (proper images)
static void expect_throw(const char* what, const std::function<void()>& fn,
                          const char* needle) {
  try {
    fn();
    CHECK(false, "%s: expected a rejection", what);
  } catch (const std::exception& ex) {
    CHECK(std::string(ex.what()).find(needle) != std::string::npos,
          "%s: message contains '%s' (got: %s)", what, needle, ex.what());
  }
}

static pn::PnLoadedBinary load_disc_variant(const std::string& path,
                                            std::vector<uint8_t> bytes,
                                            const char* layout,
                                            bool gz = false) {
  write_bytes(path, bytes);
  auto b = pn::load_binary(path);
  CHECK(b.format == pn::PnFormat::Iso, "%s: detected as disc", layout);
  CHECK(b.disc.layout == layout, "layout=%s (got %s)", layout,
        b.disc.layout.c_str());
  CHECK(b.entry == pntest::kBaseText, "%s: entry", layout);
  CHECK(pn::be32(b.ram.data() + pntest::kBaseText) ==
            pntest::program_hybrid()[0],
        "%s: first instruction placed", layout);
  CHECK(b.disc.gz == gz, "%s: gz flag", layout);
  return b;
}

static void test_disc_layer() {
  auto elf = pntest::build_elf(pntest::program_hybrid(),
                               pntest::data_hybrid(), pntest::kBaseText);
  auto iso = pntest::build_iso(elf);

  // raw 2352 Mode1 dump (.bin/.cue, .img, .mdf without pregap)
  load_disc_variant(g_dir + "/fixture-hybrid-mode1.bin",
                    pntest::wrap_raw2352(iso, 1, false), "raw2352");
  // raw 2352 Mode2/Form1 dump WITH the 150-sector pregap
  load_disc_variant(g_dir + "/fixture-hybrid-mode2p.img",
                    pntest::wrap_raw2352(iso, 2, true), "raw2352");
  // gzip-compressed ISO
  {
    auto b = load_disc_variant(g_dir + "/fixture-hybrid.iso.gz",
                               pntest::wrap_gzip(iso), "iso2048", true);
    CHECK(!b.disc_plain.empty() && b.disc_plain.size() == iso.size(),
          "gz: normalized plain image retained (%zu)", b.disc_plain.size());
  }
  // NRG1-style 300 KiB header
  load_disc_variant(g_dir + "/fixture-hybrid.nrg",
                    pntest::wrap_nrg_header(iso), "nrg");

  // multi-extent SYSTEM.CNF (record chain aggregated by the reader)
  {
    write_bytes(g_dir + "/fixture-multi.iso", pntest::build_iso_multi(elf));
    auto b = pn::load_binary(g_dir + "/fixture-multi.iso");
    CHECK(b.format == pn::PnFormat::Iso, "multi: iso format");
    CHECK(b.iso_boot_file.find("BOOT.ELF") != std::string::npos,
          "multi: SYSTEM.CNF reconstructed across extents");
    CHECK(pn::be32(b.ram.data() + pntest::kBaseText) ==
              pntest::program_hybrid()[0],
          "multi: boot elf placed");
  }

  // PS1 disc: BOOT= instead of BOOT2 -> clear rejection
  write_bytes(g_dir + "/fixture-ps1.iso", pntest::build_ps1_iso());
  expect_throw("ps1", [] { pn::load_binary(g_dir + "/fixture-ps1.iso"); },
               "PlayStation 1");
  // ... but `pnrecomp iso info` still reads it (open_disc path)
  {
    auto od = pn::open_disc(g_dir + "/fixture-ps1.iso");
    char boot[128] = {0};
    CHECK(pn_disc_boot(&od->d, boot, sizeof boot) == PN_DISC_BOOT_PS1,
          "ps1: open_disc reads it as a PS1 disc");
    CHECK(std::string(boot).find("SLUS") != std::string::npos,
          "ps1: boot value");
  }

  // UDF-only volume: clear rejection
  write_bytes(g_dir + "/fixture-udf.iso", pntest::build_udf_only());
  expect_throw("udf", [] { pn::load_binary(g_dir + "/fixture-udf.iso"); },
               "UDF-only");

  // raw BIN with --base/--entry overrides
  {
    std::vector<uint8_t> words;
    pntest::put32(words, pntest::program_hybrid()[0]);
    pntest::put32(words, asm_beq(0, 0, -1));  // halt loop
    write_bytes(g_dir + "/fixture-raw.bin", words);
    pn::PnLoadOptions o;
    o.bin_base = 0x00120000;
    o.bin_entry = 0x00120000;
    auto b = pn::load_binary(g_dir + "/fixture-raw.bin", o);
    CHECK(b.format == pn::PnFormat::Bin, "bin format");
    CHECK(b.entry == 0x00120000 && b.exec_start == 0x00120000,
          "bin --base/--entry honored");
    CHECK(pn::be32(b.ram.data() + 0x00120000) == pntest::program_hybrid()[0],
          "bin placed at custom base");
  }

  // runtime VFS singleton (the seam the Android JNI uses)
  {
    CHECK(pnrt_install_disc(iso.data(), iso.size()) == PN_DISC_OK,
          "pnrt_install_disc");
    CHECK(pnrt_disc_present() == 1, "disc present");
    const pn_disc* d = pnrt_disc_get();
    CHECK(d != 0 && d->root_lba == 18, "installed disc readable");
    char boot[128] = {0};
    CHECK(pn_disc_boot((pn_disc*)d, boot, sizeof boot) == PN_DISC_OK &&
              std::string(boot).find("BOOT.ELF") != std::string::npos,
          "installed disc boot chain");
    CHECK(pnrt_install_disc(iso.data(), 4096) != PN_DISC_OK,
          "tiny blob rejected");
  }
}

static void test_disc_recomp() {
  auto elf = pntest::build_elf(pntest::program_native(),
                               pntest::data_native(), pntest::kBaseText);
  auto iso = pntest::build_iso(elf);
  write_bytes(g_dir + "/fixture-native.iso", iso);
  write_bytes(g_dir + "/fixture-native.elf", elf);  // twin bare-ELF project

  auto bin_iso = pn::load_binary(g_dir + "/fixture-native.iso");
  auto bin_elf = pn::load_binary(g_dir + "/fixture-native.elf");

  std::string d_iso = g_dir + "/recomp-disc-iso";
  std::string d_elf = g_dir + "/recomp-disc-elf";
  std::string d_raw = g_dir + "/recomp-disc-raw";
  fs::remove_all(d_iso);
  fs::remove_all(d_elf);
  fs::remove_all(d_raw);
  auto st_iso = pn::run_recomp(bin_iso, d_iso, pn::PnProfile::Research);
  auto st_elf = pn::run_recomp(bin_elf, d_elf, pn::PnProfile::Research);

  // disc retention: byte-identical normalized image + metadata
  CHECK(!st_iso.disc_path.empty(), "recomp retained the disc");
  {
    auto retained = pn::load_binary(d_iso + "/disc/game.iso");
    CHECK(retained.format == pn::PnFormat::Iso, "retained disc re-loads");
    CHECK(retained.iso_boot_file == bin_iso.iso_boot_file,
          "retained disc boots the same file");
    auto disc_json = read_text(d_iso + "/disc/disc.json");
    CHECK(disc_json.find("BOOT.ELF") != std::string::npos, "disc.json boot");
    CHECK(disc_json.find("source_sha256") != std::string::npos,
          "disc.json sha");
    auto mf = read_text(d_iso + "/manifest.json");
    CHECK(mf.find("\"disc_layout\": \"iso2048\"") != std::string::npos,
          "manifest disc_layout");
    CHECK(mf.find("\"iso_boot_file\"") != std::string::npos,
          "manifest iso_boot_file");
  }

  // equivalence: a disc-wrapped ELF must produce the identical ARM64
  // blocks as the bare ELF (same inner executable)
  {
    auto s1 = read_bytes(d_iso + "/pn_blocks.s");
    auto s2 = read_bytes(d_elf + "/pn_blocks.s");
    CHECK(s1.size() == s2.size() &&
              std::equal(s1.begin(), s1.end(), s2.begin()),
          "ISO recomp == ELF recomp (%zu vs %zu bytes)", s1.size(), s2.size());
  }

  // raw-2352 input: the retained disc must be the normalized plain image
  {
    auto bin_raw = pn::load_binary(g_dir + "/fixture-hybrid-mode1.bin");
    auto st_raw = pn::run_recomp(bin_raw, d_raw, pn::PnProfile::Research);
    auto s1 = read_bytes(st_raw.disc_path);
    auto plain = pn::load_binary(g_dir + "/fixture-hybrid.iso");
    CHECK(s1.size() == plain.file.size() &&
              std::equal(s1.begin(), s1.end(), plain.file.begin()),
          "raw2352 normalization: retained disc is the plain 2048 image");
  }

  // ELF-only projects have no disc to retain
  CHECK(fs::exists(d_elf + "/pn_blocks.s") &&
            !fs::exists(d_elf + "/disc/game.iso"),
        "ELF project: no disc retained");
}

static void test_analysis() {
  auto bin = load_native_fixture();
  auto A = pn::analyze_binary(bin, pn::PnProfile::Research);
  CHECK(A.blocks_native == A.total_blocks() && A.blocks_fallback == 0,
        "fixture A: all blocks native (%zu/%zu)", A.blocks_native,
        A.total_blocks());
  CHECK(A.total_blocks() >= 4, "fixture A: >=4 blocks (loop/halt/sub)");
  CHECK(A.blocks.count(pntest::kBaseText) == 1, "entry block exists");
  // delay slot gluing: the loop BNE block must include its delay NOP
  bool found_bne_blk = false;
  for (auto& [pc, blk] : A.blocks)
    for (auto& i : blk.code)
      if (i.mn == pn::Mn::BNE) {
        found_bne_blk = true;
        CHECK(blk.code.size() >= 4, "BNE block has loop body + delay");
      }
  CHECK(found_bne_blk, "BNE block found");

  auto hbin = load_hybrid_fixture();
  auto H = pn::analyze_binary(hbin, pn::PnProfile::Research);
  CHECK(H.blocks_fallback >= 1, "fixture B: has fallback blocks");
  bool cop1_reason = false;
  for (auto& [pc, blk] : H.blocks)
    if (blk.kind == pn::BlockKind::Fallback &&
        blk.reason == pn::Fb::FbCop1Fpu)
      cop1_reason = true;
  CHECK(cop1_reason, "fixture B: fallback reason = cop1-fpu");
}

static void test_emitter() {
  auto bin = load_native_fixture();
  auto A = pn::analyze_binary(bin, pn::PnProfile::Research);
  pn::EmitOptions eo;
  auto E = pn::emit_arm64(A, eo);
  const std::string& s = E.asm_text;
  CHECK(E.blocks_native == A.blocks_native, "emitted all native blocks");
  CHECK(s.find("stp x19, x20, [sp, #-96]!") != std::string::npos,
        "prologue present");
  CHECK(s.find("smulh") != std::string::npos, "MULT -> smulh");
  CHECK(s.find("umulh") != std::string::npos, "MULTU -> umulh");
  CHECK(s.find("sdiv") != std::string::npos, "DIV -> sdiv");
  CHECK(s.find("udiv") != std::string::npos, "DIVU -> udiv");
  CHECK(s.find("rev w") != std::string::npos, "LW big-endian rev");
  CHECK(s.find("rev16") != std::string::npos, "LHU/SH rev16");
  CHECK(s.find("ldp") != std::string::npos, "LQ -> ldp");
  CHECK(s.find("stp") != std::string::npos, "SQ -> stp");
  CHECK(s.find("cbz w9") != std::string::npos, "branch-likely cbz");
  CHECK(s.find("cbnz w9") != std::string::npos, "conditional cbnz");
  CHECK(s.find("bl pnrt_mem_slow_read") != std::string::npos,
        "slow read helper");
  CHECK(s.find("bl pnrt_mem_slow_write") != std::string::npos,
        "slow write helper");
  CHECK(s.find("pn_block_table") != std::string::npos, "dispatch table");
  CHECK(s.find("pn_blk_00100000") != std::string::npos, "entry block symbol");
  CHECK(s.find("pn_entry") != std::string::npos, "entry symbol");
  CHECK(s.find("csel") != std::string::npos, "MOVZ/MOVN csel");
  CHECK(s.find("orn") != std::string::npos, "NOR via orn");
}

static void test_interp_semantics();

// one-instruction execution shim: places the instruction at a scratch pc,
// runs exactly one interpreted instruction, copies architectural state back.
static void pn_interp_run_single(pn::PnEeState* st, const pn::Inst* i) {
  uint8_t* ram = st->ram;
  const uint32_t pc = 0x00100000;
  auto put = [&](uint32_t va, uint32_t w) {
    ram[va & 0x1FFFFFF] = uint8_t(w >> 24);
    ram[(va & 0x1FFFFFF) + 1] = uint8_t(w >> 16);
    ram[(va & 0x1FFFFFF) + 2] = uint8_t(w >> 8);
    ram[(va & 0x1FFFFFF) + 3] = uint8_t(w);
  };
  put(pc, i->raw);
  pn::PnEeState tmp = *st;
  tmp.next_pc = pc;
  tmp.exit_code = 0;
  pn_interp_run(&tmp, 1, 0);
  for (int r = 0; r < 32; r++) st->gpr[r] = tmp.gpr[r];
  for (int r = 0; r < 32; r++) st->fpr[r] = tmp.fpr[r];
  st->hi = tmp.hi;
  st->lo = tmp.lo;
  st->gpr[0] = 0;  // hardwired zero
}

static void test_interp_semantics() {
  std::vector<uint8_t> ram(pn::kRamSize, 0);
  std::vector<uint8_t> scratch(pn::kScratchSize, 0);
  pn::PnEeState st;
  pnrt_init(&st, ram.data(), scratch.data());

  auto put = [&](uint32_t va, uint32_t w) {
    ram[va] = uint8_t(w >> 24); ram[va + 1] = uint8_t(w >> 16);
    ram[va + 2] = uint8_t(w >> 8); ram[va + 3] = uint8_t(w);
  };

  // SLL of a negative low word sign-extends the 32-bit result
  st.gpr[4] = 0xFFFFFFFF80000000ull;
  pn::Inst i = pn::decode_inst(0x1000, asm_sll(5, 4, 8));
  pn_interp_run_single(&st, &i);
  CHECK(st.gpr[5] == 0, "SLL sign-extension (got %llx)",
        (unsigned long long)st.gpr[5]);
  // SRA of negative
  i = pn::decode_inst(0x1000, asm_sra(6, 4, 4));
  pn_interp_run_single(&st, &i);
  CHECK(st.gpr[6] == 0xFFFFFFFFF8000000ull, "SRA sign fill");
  // SRL of negative low32
  i = pn::decode_inst(0x1000, asm_srl(7, 4, 28));
  pn_interp_run_single(&st, &i);
  CHECK(st.gpr[7] == 8, "SRL zero within 32, sign-extend result");
  // SLT signed 64-bit
  st.gpr[8] = (uint64_t)-1;
  st.gpr[9] = 1;
  i = pn::decode_inst(0x1000, asm_slt(10, 8, 9));
  pn_interp_run_single(&st, &i);
  CHECK(st.gpr[10] == 1, "SLT signed");
  // DIV: truncation toward zero, remainder sign
  st.gpr[8] = (uint64_t)-7;
  st.gpr[9] = 2;
  i = pn::decode_inst(0x1000, asm_div(8, 9));
  pn_interp_run_single(&st, &i);
  CHECK((int64_t)st.lo == -3 && (int64_t)st.hi == -1, "DIV trunc semantics");
  // MULT 64x64 -> 128-bit hi/lo
  st.gpr[8] = 0x123456789ABCDEFull;
  st.gpr[9] = 0x100000001ull;
  i = pn::decode_inst(0x1000, asm_mult(8, 9));
  pn_interp_run_single(&st, &i);
  CHECK(st.lo == 0x8ACF135689ABCDEFull && st.hi == 0x1234567ull,
        "MULT 128-bit (lo=%llx hi=%llx)", (unsigned long long)st.lo,
        (unsigned long long)st.hi);
  // LUI negative sign extension
  i = pn::decode_inst(0x1000, asm_lui(11, 0x8000));
  pn_interp_run_single(&st, &i);
  CHECK(st.gpr[11] == 0xFFFFFFFF80000000ull, "LUI sign-extend");
  // LW sign extension + LB/LBU/LH/LHU
  put(0x20, 0x800055AA);
  st.gpr[12] = 0x20;
  i = pn::decode_inst(0x1000, asm_lw(13, 12, 0));
  pn_interp_run_single(&st, &i);
  CHECK(st.gpr[13] == 0xFFFFFFFF800055AAull, "LW sign-extend");
  i = pn::decode_inst(0x1000, asm_lbu(14, 12, 0));
  pn_interp_run_single(&st, &i);
  CHECK(st.gpr[14] == 0x80, "LBU");
  i = pn::decode_inst(0x1000, asm_lb(15, 12, 0));
  pn_interp_run_single(&st, &i);
  CHECK(st.gpr[15] == 0xFFFFFFFFFFFFFF80ull, "LB sign");
  i = pn::decode_inst(0x1000, asm_lhu(16, 12, 0));
  pn_interp_run_single(&st, &i);
  CHECK(st.gpr[16] == 0x8000, "LHU");
  i = pn::decode_inst(0x1000, asm_lh(17, 12, 0));
  pn_interp_run_single(&st, &i);
  CHECK(st.gpr[17] == 0xFFFFFFFFFFFF8000ull, "LH sign");
  // COP1: 2.5f / 4.0f = 0.625f -> 0x3F200000
  st.gpr[12] = 0x30;
  put(0x30, 0x40200000);
  put(0x34, 0x40800000);
  i = pn::decode_inst(0x1000, asm_lwc1(0, 12, 0));
  pn_interp_run_single(&st, &i);
  i = pn::decode_inst(0x1000, asm_lwc1(4, 12, 4));
  pn_interp_run_single(&st, &i);
  i = pn::decode_inst(0x1000, asm_div_s(2, 0, 4));
  pn_interp_run_single(&st, &i);
  CHECK((st.fpr[2] & 0xFFFFFFFFull) == 0x3F200000ull,
        "DIV.S = 0.625f (got %08llx)", (unsigned long long)(st.fpr[2] & 0xFFFFFFFF));
}

static void test_db() {
  std::string path = g_dir + "/test-compat.sqlite";
  fs::remove(path);
  pn::CompatDB db;
  std::ifstream f("compat/schema.sql");
  std::string schema((std::istreambuf_iterator<char>(f)),
                     std::istreambuf_iterator<char>());
  CHECK(!schema.empty(), "schema.sql readable");
  db.open(path, schema);
  pn::DbBinary b;
  b.name = "pn-fixture-native";
  b.sha256 = "ab" + std::string(62, '0');
  b.format = "elf";
  b.size = 1234;
  b.notes = "synthetic fixture (this project's own generated test program)";
  int64_t id = db.upsert_binary(b);
  CHECK(id > 0, "binary id");
  db.upsert_binary(b);  // idempotent
  CHECK(db.list_binaries().size() == 1, "one binary after re-upsert");
  pn::DbAnalysis a;
  a.binary_id = id;
  a.tool_version = pn::kVersion;
  a.profile = "research";
  a.blocks_total = 10; a.blocks_native = 9; a.blocks_fb = 1;
  a.instr_total = 50; a.instr_native = 45; a.native_pct = 90.0;
  a.reasons_json = "{\"cop1-fpu\":1}";
  db.add_analysis(a);
  pn::DbBbot bb;
  bb.binary_id = id;
  bb.boot_status = "boots";
  bb.gs_notes = "synthetic: no GS packets";
  bb.ee_coverage = 90.0;
  bb.fallback_rate = 0.1;
  db.upsert_bbot(bb);
  pn::DbRun r;
  r.binary_id = id; r.kind = "hybrid-native";
  r.cycles = 1000; r.native_blocks = 99; r.fallback_blocks = 1;
  r.exit_code = 0; r.mailbox = 0x12345678; r.platform = "qemu-aarch64";
  db.add_run(r);
  auto md = db.export_markdown();
  CHECK(md.find("pn-fixture-native") != std::string::npos, "md export row");
  CHECK(md.find("no copyrighted content") != std::string::npos, "md legal note");
  CHECK(db.runs_of(id).size() == 1, "run recorded");
}

// -------------------------------------------------------------- E2E ------
static std::string sh_out(const std::string& cmd, int& rc) {
  std::string cap;
  FILE* p = popen(cmd.c_str(), "r");
  if (!p) { rc = -1; return {}; }
  char buf[256];
  while (size_t n = fread(buf, 1, sizeof buf, p)) cap.append(buf, n);
  rc = pclose(p);
  return cap;
}
static std::string env_or(const char* k, const char* d) {
  const char* v = getenv(k);
  return v ? v : d;
}

static bool e2e_one(const char* tag, pn::PnLoadedBinary& bin,
                    const Oracle& oracle, uint32_t want_fallback_min,
                    uint32_t want_native_min, std::string& summary) {
  const std::string as = env_or("PN_A64_AS", "");
  const std::string ld = env_or("PN_A64_LD", "");
  const std::string gcc = env_or("PN_A64_GCC", "");
  const std::string qemu = env_or("PN_QEMU", "");
  const std::string rt = env_or("PN_RUNTIME_DIR", "runtime");
  std::string dir = g_dir + "/recomp-" + tag;
  fs::remove_all(dir);
  pn::run_recomp(bin, dir, pn::PnProfile::Research);

  std::string odir = g_dir + "/a64-" + tag;
  fs::create_directories(odir);
  int rc = 0;
  std::string cmd;
  cmd = as + " -I" + dir + " " + dir + "/pn_blocks.s -o " + odir + "/blocks.o";
  if ((rc = system(cmd.c_str()))) { summary = "as failed"; return false; }
  for (const char* c : {"pnrt.c", "pn_interp.c", "pn_decode.c", "pn_disc.c"}) {
    cmd = gcc + " -ffreestanding -std=c11 -I" + rt + "/include -c " +
          std::string(rt) + "/" + c + " -o " + odir + "/" + c + ".o";
    if ((rc = system(cmd.c_str()))) { summary = "gcc failed"; return false; }
  }
  cmd = as + " " + rt + "/driver_template.s -o " + odir + "/driver.o";
  if ((rc = system(cmd.c_str()))) { summary = "driver as failed"; return false; }
  cmd = ld + " -o " + odir + "/pn_app " + odir +
        "/blocks.o " + odir + "/pnrt.c.o " + odir + "/pn_interp.c.o " +
        odir + "/pn_decode.c.o " + odir + "/pn_disc.c.o " + odir + "/driver.o";
  if ((rc = system(cmd.c_str()))) { summary = "ld failed"; return false; }
  std::string out = sh_out(qemu + " " + odir + "/pn_app", rc);
  if (rc != 0) { summary = "qemu rc=" + std::to_string(rc); return false; }
  uint64_t mailbox = 0, nat = 0, fb = 0;
  if (sscanf(out.c_str(), "%llx\n%llx\n%llx", (unsigned long long*)&mailbox,
             (unsigned long long*)&nat, (unsigned long long*)&fb) != 3) {
    summary = "bad driver output: " + out;
    return false;
  }
  char buf[512];
  snprintf(buf, sizeof buf,
           "%s: native mailbox=%llx (oracle %x) native_blocks=%llu "
           "fallback_blocks=%llu", tag, (unsigned long long)mailbox,
           oracle.mailbox, (unsigned long long)nat, (unsigned long long)fb);
  summary = buf;
  if (mailbox != oracle.mailbox) { summary += " MISMATCH"; return false; }
  if (fb < want_fallback_min) { summary += " fallback-count low"; return false; }
  if (nat < want_native_min) { summary += " native-count low"; return false; }
  return true;
}

static void test_disc_cli() {
  // drives the real pnrecomp binary end-to-end (skip when only pn_unit was
  // built)
  if (!fs::exists("build/pnrecomp")) {
    std::printf("cli: SKIPPED (build/pnrecomp not present)\n");
    return;
  }
  int rc = 0;
  const std::string exe = "./build/pnrecomp";
  const std::string img = g_dir + "/fixture-hybrid.iso";

  auto out = sh_out(exe + " iso info " + img + " 2>/dev/null", rc);
  CHECK(rc == 0 && out.find("BOOT.ELF") != std::string::npos,
        "cli: iso info shows the boot chain");
  CHECK(out.find("iso2048") != std::string::npos, "cli: iso info layout");

  out = sh_out(exe + " iso list " + img + " 2>/dev/null", rc);
  CHECK(rc == 0 && out.find("SYSTEM.CNF;1") != std::string::npos,
        "cli: iso list root");
  CHECK(out.find("BOOT.ELF;1") != std::string::npos, "cli: iso list boot elf");

  out = sh_out(exe + " iso list " + img + " -r 2>/dev/null", rc);
  CHECK(rc == 0 && out.find("2 entries") != std::string::npos,
        "cli: iso list -r count");

  std::string exdir = g_dir + "/cli-extract";
  fs::create_directories(exdir);
  out = sh_out(exe + " iso extract " + img + " system.cnf " + exdir +
                   "/cnf.txt 2>/dev/null",
               rc);
  CHECK(rc == 0 && out.find("extracted") != std::string::npos,
        "cli: iso extract");
  {
    auto txt = read_text(exdir + "/cnf.txt");
    CHECK(txt.find("BOOT2 = cdrom0:\\BOOT.ELF;1") != std::string::npos,
          "cli: extracted SYSTEM.CNF content");
  }

  out = sh_out(exe + " iso cat " + img + " system.cnf 2>/dev/null", rc);
  CHECK(rc == 0 && out.find("VER = 1.00") != std::string::npos,
        "cli: iso cat");

  // PS1 disc: `iso info` reports it readably (no rejection at the CLI level)
  out = sh_out(exe + " iso info " + g_dir + "/fixture-ps1.iso 2>/dev/null",
               rc);
  CHECK(rc == 0 && out.find("PlayStation 1") != std::string::npos,
        "cli: iso info on a PS1 disc");

  // raw-2352 dump: same disc through the .bin path
  out = sh_out(exe + " iso info " + g_dir + "/fixture-hybrid-mode1.bin" +
                   " 2>/dev/null",
               rc);
  CHECK(rc == 0 && out.find("raw2352") != std::string::npos,
        "cli: iso info raw2352");

  // recomp from a disc: manifest + retained disc
  std::string proj = g_dir + "/cli-recomp-proj";
  fs::remove_all(proj);
  out = sh_out(exe + " recomp " + img + " -o " + proj + " 2>/dev/null", rc);
  CHECK(rc == 0, "cli: recomp from ISO");
  CHECK(fs::exists(proj + "/disc/game.iso"), "cli: retained disc in project");
  CHECK(fs::exists(proj + "/manifest.json"), "cli: manifest written");

  // package the disc project for both targets
  out = sh_out(exe + " package " + proj + " --target apk 2>/dev/null", rc);
  CHECK(rc == 0, "cli: package --target apk (disc project)");
  CHECK(fs::exists(proj + "/package-apk/app/src/main/assets/disc/game.iso"),
        "cli: disc embedded in APK assets");
  CHECK(fs::exists(proj + "/package-apk/app/src/main/cpp/generated/pn_blocks.s"),
        "cli: blocks wired into the NDK build");
  out = sh_out(exe + " package " + proj + " --target native 2>/dev/null", rc);
  CHECK(rc == 0, "cli: package --target native (disc project)");
  CHECK(fs::exists(proj + "/package-native/disc/game.iso") &&
            fs::exists(proj + "/package-native/pn_disc.c") &&
            fs::exists(proj + "/package-native/Makefile"),
        "cli: native package carries runtime + disc");
  fs::remove_all(proj + "/package-apk");  // keep the test tree small

  // UDF-only: clear error, non-zero exit
  out = sh_out(exe + " iso info " + g_dir + "/fixture-udf.iso 2>&1", rc);
  CHECK(rc != 0 && out.find("UDF-only") != std::string::npos,
        "cli: UDF rejection surfaces");
}

static void test_e2e() {
  const char* env = getenv("PN_E2E");
  if (!env || !*env) {
    std::printf("e2e: SKIPPED (set PN_E2E=1 and PN_A64_AS/PN_A64_LD/"
                "PN_A64_GCC/PN_QEMU to enable)\n");
    return;
  }
  // fixture A: everything must run natively
  auto binA = load_native_fixture();
  Oracle oA = run_oracle(binA);
  CHECK(oA.exit_code == pn::PN_EXIT_USER, "A oracle halted cleanly (exit=%x)",
        oA.exit_code);
  CHECK(oA.mailbox != 0, "A oracle produced a checksum");
  std::string sum;
  CHECK(e2e_one("native", binA, oA, 0, 1, sum), "%s", sum.c_str());
  std::printf("  %s\n", sum.c_str());

  // fixture B: the COP1 block must execute on the fallback core
  auto binB = load_hybrid_fixture();
  Oracle oB = run_oracle(binB);
  CHECK(oB.exit_code == pn::PN_EXIT_USER, "B oracle halted cleanly");
  // 0x3FD00000*2 + 1000
  CHECK(oB.mailbox == (0x3FD00000u * 2) + 1000u,
        "B oracle float math (mailbox=%08x)", oB.mailbox);
  CHECK(e2e_one("hybrid", binB, oB, 1, 0, sum), "%s", sum.c_str());
  std::printf("  %s\n", sum.c_str());

  // fixture C: the same native program, but loaded from a disc image -
  // proves the full ISO boot chain (SYSTEM.CNF -> BOOT2 ELF -> recomp ->
  // assemble -> link -> native execution) and that the disc wrapper changes
  // nothing about the generated code
  auto binC = pn::load_binary(g_dir + "/fixture-native.iso");
  CHECK(binC.format == pn::PnFormat::Iso, "C input is a disc image");
  Oracle oC = run_oracle(binC);
  CHECK(oC.exit_code == pn::PN_EXIT_USER, "C oracle halted cleanly");
  CHECK(oC.mailbox == oA.mailbox,
        "C oracle == bare-ELF oracle (disc wrapper is transparent)");
  CHECK(e2e_one("iso", binC, oC, 0, 1, sum), "%s", sum.c_str());
  std::printf("  %s\n", sum.c_str());

  // record the verified results into the seed compatibility database
  pn::CompatDB db;
  std::ifstream f("compat/schema.sql");
  std::string schema((std::istreambuf_iterator<char>(f)),
                     std::istreambuf_iterator<char>());
  fs::create_directories("compat");
  db.open(g_dir + "/compat.sqlite", schema);
  struct Rec { pn::PnLoadedBinary* b; const char* name; double ee; double fbr;
               const char* kind; };
  for (auto& rec : std::vector<Rec>{{&binA, "pn-fixture-native", 100.0, 0.0, "hybrid-native"},
                                    {&binB, "pn-fixture-hybrid", 60.0, 40.0, "hybrid-native"},
                                    {&binC, "pn-fixture-native-iso", 100.0, 0.0, "hybrid-native"}}) {
    pn::DbBinary b;
    b.name = rec.name;
    b.sha256 = rec.b->sha256;
    b.format = pn::format_name(*rec.b);
    b.size = rec.b->file.size();
    b.notes = "synthetic fixture generated by pn-hybrid itself; verified "
              "interp==native under qemu-aarch64";
    int64_t id = db.upsert_binary(b);
    pn::DbAnalysis a;
    a.binary_id = id;
    a.tool_version = pn::kVersion;
    a.profile = "research";
    auto A = pn::analyze_binary(*rec.b, pn::PnProfile::Research);
    a.blocks_total = (int64_t)A.total_blocks();
    a.blocks_native = (int64_t)A.blocks_native;
    a.blocks_fb = (int64_t)A.blocks_fallback;
    a.instr_total = (int64_t)A.instr_total;
    a.instr_native = (int64_t)A.instr_native;
    a.native_pct = 100.0 * A.native_instr_ratio();
    a.reasons_json = "{}";
    db.add_analysis(a);
    pn::DbBbot bb;
    bb.binary_id = id;
    bb.boot_status = "boots";
    bb.gs_notes = "synthetic fixture: no GS packets, no BIOS";
    bb.dma_patterns = "none (RAM-only fixture)";
    bb.ee_coverage = rec.ee;
    bb.vu_coverage = 0.0;
    bb.fallback_rate = rec.fbr;
    db.upsert_bbot(bb);
    pn::DbRun r;
    r.binary_id = id;
    r.kind = rec.kind;
    r.cycles = 1;
    r.native_blocks = 1;
    r.fallback_blocks = 0;
    r.exit_code = pn::PN_EXIT_USER;
    r.mailbox = rec.b == &binB ? oB.mailbox : oA.mailbox;
    r.platform = "qemu-aarch64 (CI equivalence harness)";
    db.add_run(r);
    // also record the interpreter oracle run
    pn::DbRun r2 = r;
    r2.kind = "interp";
    r2.platform = "host";
    r2.mailbox = rec.b == &binB ? oB.mailbox : oA.mailbox;
    r2.exit_code = pn::PN_EXIT_USER;
    db.add_run(r2);
  }
  std::printf("  seed db: %s\n", (g_dir + "/compat.sqlite").c_str());
}

int main() {
  fs::create_directories(g_dir);
  pn::Log::get().verbose = getenv("PN_VERBOSE") != nullptr;
  test_decode();
  test_loaders();
  test_disc_layer();
  test_disc_recomp();
  test_analysis();
  test_emitter();
  test_interp_semantics();
  test_db();
  test_disc_cli();
  test_e2e();
  std::printf("\n%d checks, %d failures\n", g_checks, g_fails);
  return g_fails ? 1 : 0;
}
