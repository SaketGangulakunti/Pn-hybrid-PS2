// SPDX-License-Identifier: GPL-3.0-or-later
// pn-gui engine bridge: C ABI surface over the pn-hybrid recompiler
// library, consumed by apps/win32/gui.c (pure Win32 C, no C++ knowledge).
//
// All entry points catch engine exceptions and report through
// pngui_last_error(); returned strings are owned by the bridge and stay
// valid until the next call on the same slot. Entry points may be called
// from the GUI worker thread; only one worker may be in flight at a time
// (the engine pipeline is single-threaded by design).
//
// 1.3 additions: live progress + cooperative cancel (every long engine
// stage reports (stage, 0..1) and can be aborted by the user instead of
// freezing the window), streamed retail-disc loading (bounded memory for
// multi-GiB ISOs), and APK packaging from the workbench.
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <windows.h>

#include "pn/analysis.hpp"
#include "pn/binary.hpp"
#include "pn/host_stubs.hpp"
#include "pn/iso_build.hpp"
#include "pn/pipeline.hpp"

namespace fs = std::filesystem;

extern "C" {

// ------------------------------------------------------------- session ----
struct PnGuiSession {
  pn::PnLoadedBinary bin;
  std::unique_ptr<pn::PnOpenedDisc> disc;
  pn::PnAnalysis analysis;
  bool analyzed = false;
};

static std::unique_ptr<PnGuiSession> g_sess;
static pn::PnProfile g_profile = pn::PnProfile::Research;
static char g_err_buf[1024];

const char* pngui_last_error(void) { return g_err_buf; }

static void set_err(const char* what, const std::exception& e) {
  snprintf(g_err_buf, sizeof g_err_buf, "%s: %s", what, e.what());
}

static pn::PnProfile profile_from(const char* s) {
  if (s && !strcmp(s, "compat")) return pn::PnProfile::Compat;
  if (s && !strcmp(s, "max-native")) return pn::PnProfile::MaxNative;
  return pn::PnProfile::Research;
}

const char* pngui_profile_get(void) { return pn::profile_name(g_profile); }
void pngui_profile_set(const char* name) { g_profile = profile_from(name); }

// Engine log redirection into the GUI console panel. The sink runs on the
// worker thread: gui.c marshals lines to the UI thread itself.
static void (*g_log_fn)(const char* line) = nullptr;
static void log_trampoline(const char* line, void*) {
  if (g_log_fn) g_log_fn(line);
}
void pngui_set_log_sink(void (*fn)(const char* line)) {
  g_log_fn = fn;
  pn::Log::get().sink = fn ? log_trampoline : nullptr;
  pn::Log::get().sink_user = nullptr;
}

// ------------------------------------------------- progress + cancel ------
static void (*g_prog_fn)(const char* stage, double frac) = nullptr;
static volatile LONG g_cancel = 0;

static int progress_trampoline(void*, const char* stage, double frac) {
  if (g_prog_fn) g_prog_fn(stage, frac);
  return InterlockedCompareExchange(&g_cancel, 0, 0) ? 1 : 0;
}

void pngui_set_progress_sink(void (*fn)(const char* stage, double frac)) {
  g_prog_fn = fn;
  pn::set_progress(fn ? progress_trampoline : nullptr, nullptr);
}

void pngui_cancel(void) { InterlockedExchange(&g_cancel, 1); }

static void clear_cancel(void) { InterlockedExchange(&g_cancel, 0); }

// ---------------------------------------------------------------- open ----
int pngui_open(const char* path) {
  g_err_buf[0] = 0;
  clear_cancel();
  try {
    g_sess = std::make_unique<PnGuiSession>();
    g_sess->bin = pn::load_binary(path);
    g_sess->analysis = pn::analyze_binary(g_sess->bin, g_profile);
    g_sess->analyzed = true;
    return 0;
  } catch (const std::exception& e) {
    g_sess.reset();
    set_err("load failed", e);
    return -1;
  }
}

void pngui_close(void) { g_sess.reset(); }
int pngui_loaded(void) { return g_sess && g_sess->analyzed ? 1 : 0; }
const char* pngui_path(void) { return g_sess ? g_sess->bin.path.c_str() : ""; }

static const char* hex32(char* buf, size_t cap, uint32_t v) {
  snprintf(buf, cap, "0x%08X", v);
  return buf;
}

// Info-panel text (mirrors `pnrecomp analyze` + `iso info`).
const char* pngui_summary(void) {
  static std::string s;
  if (!g_sess || !g_sess->analyzed) return nullptr;
  char b1[16], b2[16], line[512];
  auto& B = g_sess->bin;
  auto& A = g_sess->analysis;
  s.clear();
  s += "file:       "; s += B.path; s += "\n";
  s += "format:     ";
  s += B.format == pn::PnFormat::Elf ? "ELF (EE executable)"
      : B.format == pn::PnFormat::Iso ? "disc image"
                                      : "raw BIN memory image";
  s += "\nsize:       "; s += pn::human_size(pn::input_size(B));
  if (B.format == pn::PnFormat::Iso && B.disc_external)
    s += "  [streamed: the image stays on disk, bounded memory]";
  s += "\n";
  s += "sha256:     "; s += B.sha256; s += "\n";
  s += "entry:      "; s += hex32(b1, sizeof b1, B.entry); s += "\n";
  if (B.format == pn::PnFormat::Iso) {
    s += "layout:     "; s += B.disc.layout;
    if (B.disc.gz) s += " (gzip)";
    s += "\nvolume:     '"; s += B.disc.volume_id; s += "'\n";
    snprintf(line, sizeof line, "sectors:    %llu\n",
             (unsigned long long)B.disc.units);
    s += line;
    s += "boot2:      "; s += B.iso_boot_file; s += "\n";
  }
  s += "exec range: "; s += hex32(b1, sizeof b1, B.exec_start); s += "..";
  s += hex32(b2, sizeof b2, B.exec_end); s += " (";
  snprintf(line, sizeof line, "%llu bytes)\n",
           (unsigned long long)(B.exec_end - B.exec_start));
  s += line;
  snprintf(line, sizeof line, "segments:   %zu", B.segments.size());
  s += line;
  s += B.smc_possible ? "   [self-modifying risk: writable overlap]\n" : "\n";
  if (g_sess->analyzed) {
    snprintf(line, sizeof line, "blocks:     %zu (%zu native / %zu fallback)\n",
             A.total_blocks(), A.blocks_native, A.blocks_fallback);
    s += line;
    snprintf(line, sizeof line,
             "instrs:     %zu total, %zu native-side (%.1f%%)\n",
             A.instr_total, A.instr_native, A.native_instr_ratio() * 100.0);
    s += line;
    snprintf(line, sizeof line, "profile:    %s\n", pn::profile_name(A.profile));
    s += line;
    if (!A.fallback_reasons.empty()) {
      s += "fallback:   ";
      size_t n = 0;
      for (auto& kv : A.fallback_reasons) {
        if (n++) s += ", ";
        s += pn::fb_name(kv.first);
        s += " x";
        s += std::to_string(kv.second);
      }
      s += "\n";
    }
    if (!A.unknown_opcodes.empty()) {
      s += "unknown:   ";
      size_t n = 0;
      for (auto& kv : A.unknown_opcodes) {
        if (n++ >= 8) { s += " ..."; break; }
        snprintf(line, sizeof line, "%s0x%02X x%zu", n > 1 ? ", " : "",
                 unsigned(kv.first >> 26), kv.second);
        s += line;
      }
      s += "\n";
    }
    s += "next:       Recompile -> Package APK -> gradlew assembleDebug\n";
  }
  return s.c_str();
}

// ---------------------------------------------------------- disc listing ---
struct ListWalk {
  std::string out;
  size_t n = 0;
};

static int list_visit(void* user, const char* dir_path, const char* name,
                      const pn_disc_file* f) {
  ListWalk* w = (ListWalk*)user;
  char line[512];
  const char* sep = dir_path[0] ? "\\" : "";
  snprintf(line, sizeof line, "%s %10llu  %s%s%s\n",
           (f->flags & PN_DISC_F_DIR) ? "<dir>" : "     ",
           (unsigned long long)f->size, dir_path, sep, name);
  w->out += line;
  return ++w->n >= 5000 ? 1 : 0;  // cap; first 5000 entries are plenty
}

const char* pngui_disc_listing(void) {
  static const std::string kNotDisc = "(not a disc image)";
  static std::string out;
  if (!g_sess) return nullptr;
  if (g_sess->bin.format != pn::PnFormat::Iso) return kNotDisc.c_str();
  try {
    if (!g_sess->disc) g_sess->disc = pn::open_disc(g_sess->bin.path);
    ListWalk w;
    pn_disc_walk(&g_sess->disc->d, "", list_visit, &w);
    char head[64];
    snprintf(head, sizeof head, "%zu entries (recursive)\n", w.n);
    out = head;
    out += w.out;
    return out.c_str();
  } catch (const std::exception& e) {
    set_err("disc listing failed", e);
    return nullptr;
  }
}

// -------------------------------------------------------------- extract ---
static bool write_file(const char* path, const uint8_t* d, size_t n) {
  std::ofstream f(path, std::ios::binary);
  if (!f) return false;
  f.write((const char*)d, (std::streamsize)n);
  return bool(f);
}

const char* pngui_extract_boot(const char* outpath) {
  static std::string s;
  if (!g_sess || !outpath) return nullptr;
  try {
    std::vector<uint8_t> data;
    if (g_sess->bin.format == pn::PnFormat::Iso) {
      if (!g_sess->disc) g_sess->disc = pn::open_disc(g_sess->bin.path);
      char boot[128] = {0};
      int rc = pn_disc_boot(&g_sess->disc->d, boot, sizeof boot);
      if (rc != PN_DISC_OK)
        throw std::runtime_error(rc == PN_DISC_BOOT_PS1
                                     ? "PS1 disc: no EE boot ELF"
                                     : "no SYSTEM.CNF on the disc");
      pn_disc_file f;
      if (pn_disc_lookup(&g_sess->disc->d, boot, &f) != PN_DISC_OK)
        throw std::runtime_error(std::string("boot file missing: ") + boot);
      data.resize(size_t(f.size));
      if (f.size) pn_disc_pread(&g_sess->disc->d, &f, 0, data.data(), f.size);
    } else {
      data = g_sess->bin.file;
    }
    if (!write_file(outpath, data.data(), data.size()))
      throw std::runtime_error(std::string("cannot write: ") + outpath);
    s = "extracted ";
    s += std::to_string(data.size());
    s += " bytes to ";
    s += outpath;
    s += "\nsha256: ";
    s += pn::sha256_hex(data.data(), data.size());
    return s.c_str();
  } catch (const std::exception& e) {
    set_err("extract failed", e);
    return nullptr;
  }
}

// ---------------------------------------------------------------- recomp --
const char* pngui_recomp(const char* outdir) {
  static std::string s;
  if (!g_sess || !outdir) return nullptr;
  clear_cancel();
  try {
    pn::PipelineStats st = pn::run_recomp(g_sess->bin, outdir, g_profile);
    char line[512];
    s.clear();
    snprintf(line, sizeof line,
             "recomp: %zu blocks (%zu native, %zu fallback), %.1f%% instr native\n",
             st.blocks_total, st.blocks_native, st.blocks_fallback,
             st.instr_total
                 ? 100.0 * double(st.instr_native) / double(st.instr_total)
                 : 0.0);
    s += line;
    s += "asm:     "; s += st.asm_path; s += "\n";
    s += "manifest: "; s += st.manifest_path; s += "\n";
    if (!st.disc_path.empty()) { s += "disc:    "; s += st.disc_path; s += "\n"; }
    s += "\nnext: Package APK... from this folder, or build natively with\n";
    s += "  cd "; s += outdir; s += "\n";
    s += "  scripts/native-package.Makefile (see docs/WINDOWS_GUI.md)";
    return s.c_str();
  } catch (const std::exception& e) {
    set_err("recomp failed", e);
    return nullptr;
  }
}

// --------------------------------------------------------------- package --
// The Android template root: the 'apps' folder shipped next to the GUI
// executable (release ZIP layout), or PN_HYBRID_APPS when relocated.
static std::string apps_root(void) {
  char exe[MAX_PATH] = {0};
  if (GetModuleFileNameA(NULL, exe, MAX_PATH)) {
    std::string dir(exe);
    size_t slash = dir.find_last_of("\\/");
    if (slash != std::string::npos) {
      dir.resize(slash);
      std::string cand = dir + "\\apps";
      if (fs::exists(cand)) return cand;
    }
  }
  const char* env = std::getenv("PN_HYBRID_APPS");
  if (env && fs::exists(env)) return env;
  return "";
}

static std::string sanitize_app_name(const std::string& in) {
  std::string o;
  for (char c : in) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9'))
      o += c;
    else if (o.size() && o.back() != '_')
      o += '_';
  }
  while (!o.empty() && o.back() == '_') o.pop_back();
  return o.empty() ? "PnGame" : o;
}

const char* pngui_package(const char* projectdir) {
  static std::string s;
  if (!g_sess || !projectdir) return nullptr;
  clear_cancel();
  try {
    std::string src = projectdir;
    if (!fs::exists(src + "/pn_blocks.s"))
      throw std::runtime_error(
          "no pn_blocks.s inside " + src +
          " - run Recompile... into this folder first");
    std::string apps = apps_root();
    if (apps.empty())
      throw std::runtime_error(
          "the 'apps' Android project template must sit next to the GUI "
          "executable (as shipped in the release ZIP), or PN_HYBRID_APPS "
          "must point to it");
    std::string name = sanitize_app_name(g_sess->bin.name);
    pn::ApkPackageOptions o;
    o.project_dir = src;
    o.apps_root = apps;
    o.app_name = name;
    pn::ApkPackageResult r = pn::package_apk_project(o);
    s = "APK project: ";
    s += r.out_dir;
    s += "\npackage: ";
    s += r.app_name;
    if (r.has_disc) {
      if (r.disc_embedded && !r.disc_split) {
        s += "\ndisc: embedded whole into APK assets (";
        s += pn::human_size(r.disc_size);
        s += ")";
      } else if (r.disc_embedded && r.disc_split) {
        s += "\ndisc: split into ";
        s += std::to_string(r.disc_parts);
        s += " parts of ";
        s += pn::human_size(o.part_size);
        s += " (total ";
        s += pn::human_size(r.disc_size);
        s += ")\nFIRST app launch merges the parts into the app's storage,";
        s += "\nverifies every part's sha256, then boots. No manual push.";
      } else {
        s += "\nNOTE: the disc is ";
        s += pn::human_size(r.disc_size);
        s += " - beyond the APK embedding cap, NOT embedded.\n";
        s += "The normalized copy stays at ";
        s += src;
        s += "/disc/game.iso: push it to the device\n";
        s += "(getExternalFilesDir/disc/game.iso - see docs/ADAPTERS.md).";
      }
    }
    s += "\n\nnext: cd ";
    s += r.out_dir;
    s += " && gradlew assembleDebug\n";
    s += "then: adb install app/build/outputs/apk/debug/app-debug.apk";
    return s.c_str();
  } catch (const std::exception& e) {
    set_err("package failed", e);
    return nullptr;
  }
}

// ------------------------------------------------------------- make rom ---
const char* pngui_make_rom(const char* elfpath, const char* outiso,
                           const char* volume_id) {
  static std::string s;
  if (!elfpath || !outiso) return nullptr;
  clear_cancel();
  try {
    std::ifstream f(elfpath, std::ios::binary);
    if (!f) throw std::runtime_error(std::string("cannot open ELF: ") + elfpath);
    std::vector<uint8_t> elf((std::istreambuf_iterator<char>(f)),
                             std::istreambuf_iterator<char>());
    if (elf.size() < 52 || elf[0] != 0x7F || elf[1] != 'E' || elf[2] != 'L' ||
        elf[3] != 'F')
      throw std::runtime_error(std::string("not an ELF: ") + elfpath);
    pn::PnIsoBuildOptions o;
    o.volume_id = volume_id && *volume_id ? volume_id : "PN-HYBRID";
    auto iso = pn::build_disc_image(elf, o);
    if (!write_file(outiso, iso.data(), iso.size()))
      throw std::runtime_error(std::string("cannot write: ") + outiso);
    s = "built ";
    s += outiso;
    s += ": ";
    s += std::to_string(iso.size());
    s += " bytes (";
    s += std::to_string(iso.size() / 2048);
    s += " sectors), volume '";
    s += o.volume_id;
    s += "', boot cdrom0:\\";
    s += o.boot_name;
    s += ";1";
    return s.c_str();
  } catch (const std::exception& e) {
    set_err("make ROM failed", e);
    return nullptr;
  }
}

const char* pngui_version(void) { return "pn-hybrid 1.4.0 workbench"; }

}  // extern "C"
