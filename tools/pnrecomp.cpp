// SPDX-License-Identifier: GPL-3.0-or-later
// pnrecomp - the pn-hybrid command line interface.
//
//   pnrecomp analyze   <bin> [--json] [--profile research|compat|max-native]
//                     [--base 0xVA] [--entry 0xVA]
//   pnrecomp recomp    <bin> -o <dir> [--profile ...] [--quiet-asm]
//                     [--base 0xVA] [--entry 0xVA]
//   pnrecomp package   <recomp-dir> --target apk|native [--apps-root DIR]
//                     [--name NAME] [--gradle] [--build]
//   pnrecomp run-fallback <bin> [--max-cycles N] [--db PATH] [--record]
//   pnrecomp report    <bin> [-o out.md] [--blocks-csv PATH] [--db PATH]
//   pnrecomp db        <db> list|bbots|export [--json]
//   pnrecomp iso       info|list|extract|cat <image> [args]
//   pnrecomp batch     <dir> -o <out-root> [--profile ...]
//   pnrecomp version
//
// <bin> accepts: ELF executables, PS2 disc images (plain ISO9660,
// .gz-compressed ISO, raw 2352-sector BIN/CUE/IMG/MDF, NRG with header)
// and raw BIN memory images (--base/--entry).
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include "pn/analysis.hpp"
#include "pn/arm64.hpp"
#include "pn/binary.hpp"
#include "pn/db.hpp"
#include "pn/pipeline.hpp"
#include "pn/report.hpp"
#include "pn/state.hpp"

namespace fs = std::filesystem;

// weak host stubs for the generated dispatch table (the recompiled targets
// define the real symbols in pn_blocks.s)
extern "C" {
__attribute__((weak)) extern const pn_block_entry pn_block_table[1] = {{0, 0, 0}};
__attribute__((weak)) extern const uint64_t pn_block_count = 0;
__attribute__((weak)) extern const uint64_t pn_entry = 0;
__attribute__((weak)) extern const uint8_t pn_image[1] = {0};
__attribute__((weak)) extern const uint64_t pn_image_size = 0;
__attribute__((weak)) extern const uint64_t pn_image_va = 0;
}

namespace {

pn::PnProfile parse_profile(const char* s) {
  std::string p = s ? s : "";
  if (p == "compat") return pn::PnProfile::Compat;
  if (p == "max-native") return pn::PnProfile::MaxNative;
  return pn::PnProfile::Research;
}

bool has_arg(int argc, char** argv, const char* name, const char** val) {
  for (int i = 2; i < argc; i++) {
    if (!strcmp(argv[i], name)) {
      if (val) *val = (i + 1 < argc) ? argv[i + 1] : "";
      return true;
    }
  }
  return false;
}

bool flag(int argc, char** argv, const char* name) {
  for (int i = 2; i < argc; i++)
    if (!strcmp(argv[i], name)) return true;
  return false;
}

// raw-BIN load options (--base/--entry), used by every binary command
pn::PnLoadOptions parse_load_opts(int argc, char** argv) {
  pn::PnLoadOptions o;
  const char* v = nullptr;
  if (has_arg(argc, argv, "--base", &v) && v && *v)
    o.bin_base = (uint32_t)strtoul(v, nullptr, 0);
  if (has_arg(argc, argv, "--entry", &v) && v && *v)
    o.bin_entry = (uint32_t)strtoul(v, nullptr, 0);
  return o;
}

std::string read_file_or(const std::string& path, const std::string& dflt) {
  std::ifstream f(path);
  if (!f) return dflt;
  std::string s((std::istreambuf_iterator<char>(f)),
                std::istreambuf_iterator<char>());
  return s;
}

void usage() {
  std::cout <<
    "pnrecomp - pn-hybrid hybrid PS2 EE static recompiler + emulator CLI\n"
    "\n"
    "usage: pnrecomp <command> [options]\n"
    "  analyze <bin> [--json] [--profile P]        decode + classify + coverage\n"
    "  recomp <bin> -o DIR [--profile P]           produce ARM64 blocks + manifest\n"
    "  package DIR --target apk|native [...]       build APK project / native exec\n"
    "  run-fallback <bin> [--max-cycles N]         execute on the reference core\n"
    "  report <bin> [-o MD] [--blocks-csv CSV]      compatibility report\n"
    "  db <file> list|bbots|export [--json]         compatibility database tools\n"
    "  iso info IMAGE                              disc summary + PS2 boot chain\n"
    "  iso list IMAGE [DIR] [-r]                   list disc contents\n"
    "  iso extract IMAGE CROMPATH [HOSTFILE]       extract one file\n"
    "  iso cat IMAGE CROMPATH                      dump a file to stdout\n"
    "  batch <dir> -o OUTROOT [--profile P]        process many binaries\n"
    "  version\n"
    "\n"
    "<bin> inputs: ELF, PS2 disc images (ISO9660, .gz ISO, raw 2352-sector\n"
    "  BIN/CUE/IMG/MDF, NRG), raw BIN memory images (--base/--entry override\n"
    "  the default load VA 0x00100000).\n";
}

// ------------------------------------------------------------ commands ----
int cmd_analyze(int argc, char** argv) {
  const char* path = argv[2];
  const char* prof = nullptr;
  has_arg(argc, argv, "--profile", &prof);
  auto bin = pn::load_binary(path, parse_load_opts(argc, argv));
  pn::PnAnalysis A = pn::analyze_binary(bin, parse_profile(prof));
  if (flag(argc, argv, "--json")) {
    std::cout << pn::manifest_json(A);
  } else {
    std::cout << pn::report_markdown(A);
  }
  return 0;
}

int cmd_recomp(int argc, char** argv) {
  const char* path = argv[2];
  const char* out = nullptr;
  if (!has_arg(argc, argv, "-o", &out) || !out || !*out) {
    std::cerr << "recomp: -o <outdir> is required\n";
    return 2;
  }
  const char* prof = nullptr;
  has_arg(argc, argv, "--profile", &prof);
  pn::EmitOptions eo;
  eo.comments = !flag(argc, argv, "--quiet-asm");
  auto bin = pn::load_binary(path, parse_load_opts(argc, argv));
  pn::Log::get().verbose = flag(argc, argv, "-v");
  pn::PipelineStats st = pn::run_recomp(bin, out, parse_profile(prof), eo);
  if (!st.disc_path.empty())
    std::cout << "disc retained at " << st.disc_path << "\n";
  return 0;
}

int cmd_package(int argc, char** argv) {
  const char* dir = argv[2];
  const char* target = nullptr;
  has_arg(argc, argv, "--target", &target);
  std::string tgt = target ? target : "apk";
  const char* apps_root = nullptr;
  has_arg(argc, argv, "--apps-root", &apps_root);
  const char* name = nullptr;
  has_arg(argc, argv, "--name", &name);
  std::string src = dir;
  std::string proj_name = name ? name : "pn_app";
  if (tgt == "native") {
    // assemble a native executable project
    std::string out = src + "/package-native";
    fs::create_directories(out);
    for (const char* f : {"pn_blocks.s", "pn_image.bin", "manifest.json"}) {
      if (!fs::exists(src + "/" + f)) {
        std::cerr << "package: missing " << (src + "/" + f)
                  << " (did recomp run here?)\n";
        return 2;
      }
      fs::copy_file(src + "/" + f, out + "/" + f,
                    fs::copy_options::overwrite_existing);
    }
    // runtime files (C sources + driver + ABI headers)
    const char* kRuntime[] = {"runtime/pnrt.c", "runtime/pn_interp.c",
                              "runtime/pn_decode.c", "runtime/pn_disc.c",
                              "runtime/driver_template.s",
                              "runtime/include/pnrt/pnrt.h",
                              "runtime/include/pnrt/pn_isa.h",
                              "runtime/include/pnrt/pn_disc.h"};
    for (const char* rf : kRuntime) {
      if (!fs::exists(rf)) {
        std::cerr << "package: run from the repo root (missing " << rf << ")\n";
        return 2;
      }
      fs::path srcp(rf);
      fs::path dstp = out;
      if (srcp.parent_path().filename() == "pnrt") dstp /= "pnrt";
      dstp /= srcp.filename();
      fs::create_directories(dstp.parent_path());
      fs::copy_file(srcp, dstp, fs::copy_options::overwrite_existing);
    }
    // the disc travels with the package (fallback core / CDVD access)
    if (fs::exists(src + "/disc/game.iso")) {
      fs::create_directories(out + "/disc");
      fs::copy_file(src + "/disc/game.iso", out + "/disc/game.iso",
                    fs::copy_options::overwrite_existing);
      if (fs::exists(src + "/disc/disc.json"))
        fs::copy_file(src + "/disc/disc.json", out + "/disc/disc.json",
                      fs::copy_options::overwrite_existing);
    }
    std::string mk = read_file_or("scripts/native-package.Makefile",
                                  "# missing scripts/native-package.Makefile\n");
    std::ofstream(out + "/Makefile") << mk;
    std::cout << "native package written to " << out << "\n";
    std::cout << "cd " << out << " && make run   (needs aarch64 binutils + "
                                "aarch64 gcc + qemu-user)\n";
    return 0;
  }
  // APK target: copy the Android project template and wire the blocks in
  if (!apps_root) apps_root = "apps/android";
  if (!fs::exists(apps_root)) {
    std::cerr << "package: apps root not found: " << apps_root << "\n"
              << "(run from repo root or pass --apps-root)\n";
    return 2;
  }
  std::string out = src + "/package-apk";
  fs::remove_all(out);
  fs::copy(apps_root, out, fs::copy_options::recursive);
  fs::create_directories(out + "/app/src/main/cpp/generated");
  fs::create_directories(out + "/app/src/main/assets");
  fs::copy_file(src + "/pn_blocks.s",
                out + "/app/src/main/cpp/generated/pn_blocks.s",
                fs::copy_options::overwrite_existing);
  fs::copy_file(src + "/manifest.json",
                out + "/app/src/main/assets/manifest.json",
                fs::copy_options::overwrite_existing);
  // embed the disc so the fallback core can stream assets/modules from it
  if (fs::exists(src + "/disc/game.iso")) {
    fs::create_directories(out + "/app/src/main/assets/disc");
    fs::copy_file(src + "/disc/game.iso",
                  out + "/app/src/main/assets/disc/game.iso",
                  fs::copy_options::overwrite_existing);
    if (fs::exists(src + "/disc/disc.json"))
      fs::copy_file(src + "/disc/disc.json",
                    out + "/app/src/main/assets/disc/disc.json",
                    fs::copy_options::overwrite_existing);
    std::cout << "disc embedded into APK assets ("
              << pn::human_size(fs::file_size(src + "/disc/game.iso"))
              << ")\n";
  }
  std::ofstream(out + "/app/src/main/cpp/generated/CMakeLists.txt")
      << "# generated - pulls the recompiled blocks into the APK build\n"
      << "file(GLOB PN_BLOCKS ${CMAKE_CURRENT_SOURCE_DIR}/pn_blocks.s)\n";
  std::ofstream(out + "/PACKAGE_NAME") << proj_name << "\n";
  std::cout << "APK project written to " << out << "\n";
  std::cout << "build: cd " << out << " && ./gradlew assembleDebug\n";
  return 0;
}

int cmd_run_fallback(int argc, char** argv) {
  const char* path = argv[2];
  const char* maxc = nullptr;
  has_arg(argc, argv, "--max-cycles", &maxc);
  uint64_t max = maxc ? strtoull(maxc, nullptr, 0) : 200000000ull;
  auto bin = pn::load_binary(path, parse_load_opts(argc, argv));

  // set up state + RAM image
  std::vector<uint8_t> scratch(pn::kScratchSize, 0);
  pn::PnEeState st;
  pnrt_init(&st, bin.ram.data(), scratch.data());
  pnrt_set_fallback(&st, nullptr, nullptr);
  st.next_pc = bin.entry;

  int rc = pn_interp_run(&st, max, 0);
  std::cout << "exit_code: " << st.exit_code << "\n"
            << "mailbox:   0x" << std::hex << st.mailbox << std::dec << "\n"
            << "cycles:    " << st.cycles << "\n"
            << "gpr[2] (v0): 0x" << std::hex << st.gpr[2] << std::dec << "\n";
  if (flag(argc, argv, "--record")) {
    const char* dbp = nullptr;
    has_arg(argc, argv, "--db", &dbp);
    std::string dbpath = dbp ? dbp : "compat/pn-compat.sqlite";
    pn::CompatDB db;
    db.open(dbpath, read_file_or("compat/schema.sql", ""));
    pn::DbBinary b;
    b.name = bin.name; b.sha256 = bin.sha256;
    b.format = pn::format_name(bin);
    b.size = bin.file.size();
    b.notes = "recorded by run-fallback";
    int64_t id = db.upsert_binary(b);
    pn::DbRun r;
    r.binary_id = id; r.kind = "interp";
    r.cycles = st.cycles;
    r.native_blocks = 0; r.fallback_blocks = 0;
    r.exit_code = st.exit_code; r.mailbox = st.mailbox;
    r.platform = "host";
    db.add_run(r);
    std::cout << "recorded run into " << dbpath << "\n";
  }
  return rc == 0 ? 0 : 1;
}

int cmd_report(int argc, char** argv) {
  const char* path = argv[2];
  auto bin = pn::load_binary(path, parse_load_opts(argc, argv));
  const char* prof = nullptr;
  has_arg(argc, argv, "--profile", &prof);
  pn::PnAnalysis A = pn::analyze_binary(bin, parse_profile(prof));
  std::string md = pn::report_markdown(A);
  const char* out = nullptr;
  if (has_arg(argc, argv, "-o", &out) && out && *out) {
    std::ofstream(out) << md;
    std::cout << "wrote " << out << "\n";
  } else {
    std::cout << md;
  }
  const char* csv = nullptr;
  if (has_arg(argc, argv, "--blocks-csv", &csv) && csv && *csv) {
    std::ofstream(csv) << pn::blocks_csv(A);
    std::cout << "wrote " << csv << "\n";
  }
  return 0;
}

int cmd_db(int argc, char** argv) {
  const char* dbpath = argv[2];
  pn::CompatDB db;
  db.open(dbpath, read_file_or("compat/schema.sql", ""));
  const char* sub = argv[3];
  if (!sub) {
    std::cerr << "db: missing subcommand (list|bbots|export)\n";
    return 2;
  }
  if (!strcmp(sub, "list")) {
    for (auto& b : db.list_binaries())
      std::cout << b.id << "\t" << b.name << "\t" << b.format << "\t"
                << b.sha256.substr(0, 16) << "...\n";
  } else if (!strcmp(sub, "bbots")) {
    for (auto& b : db.list_bbots())
      std::cout << b.binary_id << "\t" << b.boot_status << "\tee="
                << b.ee_coverage << "%\tfb_rate=" << b.fallback_rate << "\n";
  } else if (!strcmp(sub, "export")) {
    if (flag(argc, argv, "--json"))
      std::cout << db.export_json();
    else
      std::cout << db.export_markdown();
  } else {
    std::cerr << "db: unknown subcommand " << sub << "\n";
    return 2;
  }
  return 0;
}

// --------------------------------------------------------- iso command ----
struct ListCtx {
  int n = 0;
  bool human = true;
};

static int iso_list_visit(void* user, const char* dir_path, const char* name,
                          const pn_disc_file* f) {
  ListCtx* c = (ListCtx*)user;
  char size[32];
  snprintf(size, sizeof size, "%llu", (unsigned long long)f->size);
  std::cout << ((f->flags & PN_DISC_F_DIR) ? "  <DIR>       " : "  ")
            << size << "\t" << dir_path << (dir_path[0] ? "/" : "") << name
            << "\n";
  c->n++;
  return 0;
}

static int cmd_iso(int argc, char** argv) {
  // argv: pnrecomp iso <sub> <image> [args...]
  if (argc < 4) {
    std::cerr << "iso: usage: pnrecomp iso info|list|extract|cat IMAGE "
                 "[CROMPATH] [HOSTFILE] [-r]\n";
    return 2;
  }
  const char* sub = argv[2];
  const char* img = argv[3];
  auto od = pn::open_disc(img);  // throws with a clear reason on failure

  if (!strcmp(sub, "info")) {
    std::cout << "image:        " << od->path << "\n"
              << "layout:       " << od->layout << (od->gz ? " (gzip)" : "")
              << "\n"
              << "volume id:    " << od->d.volume_id << "\n"
              << "logical secs: " << od->units << " ("
              << pn::human_size(od->units * 2048) << ")\n";
    char boot[128] = {0};
    int rc = pn_disc_boot(&od->d, boot, sizeof boot);
    if (rc == PN_DISC_OK) {
      std::cout << "boot chain:   PS2 (BOOT2 = " << boot << ")\n";
      pn_disc_file f;
      if (pn_disc_lookup(&od->d, boot, &f) == PN_DISC_OK) {
        std::vector<uint8_t> hdr((size_t)f.size);
        if (f.size) pn_disc_pread(&od->d, &f, 0, hdr.data(), hdr.size());
        if (hdr.size() >= 52 && hdr[0] == 0x7F && hdr[1] == 'E') {
          std::cout << "boot elf:     " << f.size << " bytes, entry 0x"
                    << std::hex << pn::be32(hdr.data() + 24) << std::dec
                    << ", " << pn::be16(hdr.data() + 44)
                    << " program headers\n";
          std::cout << "boot sha256:  " << pn::sha256_hex(hdr.data(), hdr.size())
                    << "\n";
        } else {
          std::cout << "boot file:    " << f.size << " bytes (not an ELF)\n";
        }
      } else {
        std::cout << "boot file:    NOT FOUND on the disc\n";
      }
    } else if (rc == PN_DISC_BOOT_PS1) {
      std::cout << "boot chain:   PlayStation 1 (BOOT = " << boot
                << ") - out of scope for the EE recompiler\n";
    } else if (rc == PN_DISC_ERR_NO_CNF) {
      std::cout << "boot chain:   no SYSTEM.CNF\n";
    } else {
      std::cout << "boot chain:   unreadable (rc=" << rc << ")\n";
    }
    return 0;
  }
  if (!strcmp(sub, "list")) {
    bool recursive = false;
    for (int i = 4; i < argc; i++)
      if (!strcmp(argv[i], "-r") || !strcmp(argv[i], "--recursive"))
        recursive = true;
    const char* dirpath = (argc >= 5 && argv[4][0] != '-') ? argv[4] : "";
    ListCtx ctx;
    int rc;
    if (recursive) {
      rc = pn_disc_walk(&od->d, dirpath, iso_list_visit, &ctx);
    } else {
      pn_disc_file dir;
      rc = pn_disc_lookup(&od->d, dirpath, &dir);
      if (rc == PN_DISC_OK && (dir.flags & PN_DISC_F_DIR)) {
        std::string p = dirpath ? dirpath : "";
        while (!p.empty() && (p.back() == '/' || p.back() == '\\')) p.pop_back();
        rc = pn_disc_iter_dir(&od->d, &dir, p.c_str(), iso_list_visit, &ctx);
      } else if (rc == PN_DISC_OK) {
        std::cerr << "iso list: not a directory: " << dirpath << "\n";
        return 2;
      }
    }
    if (rc != PN_DISC_OK) {
      std::cerr << "iso list: lookup failed (rc=" << rc << ")\n";
      return 2;
    }
    std::cout << ctx.n << " entries\n";
    return 0;
  }
  if (!strcmp(sub, "extract") || !strcmp(sub, "cat")) {
    if (argc < 5) {
      std::cerr << "iso " << sub << ": missing CROMPATH\n";
      return 2;
    }
    const char* crom = argv[4];
    pn_disc_file f;
    int rc = pn_disc_lookup(&od->d, crom, &f);
    if (rc != PN_DISC_OK) {
      std::cerr << "iso " << sub << ": file not found: " << crom
                << " (rc=" << rc << ")\n";
      return 2;
    }
    std::vector<uint8_t> data((size_t)f.size);
    if (f.size) {
      uint64_t got = pn_disc_pread(&od->d, &f, 0, data.data(), f.size);
      if (got != f.size) {
        std::cerr << "iso " << sub << ": short read on " << crom << "\n";
        return 2;
      }
    }
    if (!strcmp(sub, "cat")) {
      std::fwrite(data.data(), 1, data.size(), stdout);
      return 0;
    }
    std::string host = argc >= 6 ? argv[5] : fs::path(crom).filename().string();
    std::ofstream o(host, std::ios::binary);
    if (!o) {
      std::cerr << "iso extract: cannot write " << host << "\n";
      return 2;
    }
    o.write((const char*)data.data(), (std::streamsize)data.size());
    o.close();
    std::cout << "extracted " << crom << " (" << f.size << " bytes) -> "
              << host << "\n";
    return 0;
  }
  std::cerr << "iso: unknown subcommand: " << sub << "\n";
  return 2;
}

int cmd_batch(int argc, char** argv) {
  const char* dirpath = argv[2];
  const char* out = nullptr;
  if (!has_arg(argc, argv, "-o", &out) || !out || !*out) {
    std::cerr << "batch: -o <outroot> is required\n";
    return 2;
  }
  const char* prof = nullptr;
  has_arg(argc, argv, "--profile", &prof);
  pn::PnProfile profile = parse_profile(prof);
  int n = 0, fail = 0;
  for (auto& e : fs::directory_iterator(dirpath)) {
    std::string p = e.path().string();
    std::string ext = e.path().extension().string();
    for (auto& c : ext) c = (char)tolower((unsigned char)c);
    if (ext != ".elf" && ext != ".iso" && ext != ".bin" && ext != ".img" &&
        ext != ".mdf" && ext != ".nrg" && ext != ".gz" && ext != ".cue")
      continue;
    try {
      auto bin = pn::load_binary(p, parse_load_opts(argc, argv));
      std::string base = e.path().stem().string();
      if (ext == ".gz") {  // strip a double extension like game.iso.gz
        std::string inner = e.path().filename().string();
        size_t dot = inner.rfind('.', inner.size() - ext.size() - 1);
        if (dot != std::string::npos) base = inner.substr(0, dot);
      }
      std::string odir = std::string(out) + "/" + base;
      pn::run_recomp(bin, odir, profile);
      n++;
    } catch (const std::exception& ex) {
      std::cerr << "batch: " << p << ": " << ex.what() << "\n";
      fail++;
    }
  }
  std::cout << "batch: " << n << " ok, " << fail << " failed\n";
  return fail ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
  try {
    if (argc < 2) { usage(); return 2; }
    std::string cmd = argv[1];
    if (cmd == "analyze" && argc >= 3) return cmd_analyze(argc, argv);
    if (cmd == "recomp" && argc >= 3) return cmd_recomp(argc, argv);
    if (cmd == "package" && argc >= 3) return cmd_package(argc, argv);
    if (cmd == "run-fallback" && argc >= 3) return cmd_run_fallback(argc, argv);
    if (cmd == "report" && argc >= 3) return cmd_report(argc, argv);
    if (cmd == "db" && argc >= 3) return cmd_db(argc, argv);
    if (cmd == "iso" && argc >= 3) return cmd_iso(argc, argv);
    if (cmd == "batch" && argc >= 3) return cmd_batch(argc, argv);
    if (cmd == "version") {
      std::cout << "pnrecomp (pn-hybrid) " << pn::kVersion
                << ", state ABI " << pn::kStateAbi << "\n";
      return 0;
    }
    usage();
    return 2;
  } catch (const std::exception& ex) {
    std::cerr << "pnrecomp: error: " << ex.what() << "\n";
    return 1;
  }
}
