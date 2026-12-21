// SPDX-License-Identifier: GPL-3.0-or-later
// pn-gui - the pn-hybrid Windows workbench (Win32, pure C, single exe).
//
// Drop a ROM / disc image / EE ELF onto the window (or use Browse):
//   Load        -> format detection, disc boot-chain parse, static analysis
//   Disc listing-> recursive ISO9660 directory walk
//   Extract     -> pull the SYSTEM.CNF boot ELF out of the image
//   Recomp      -> emit ARM64 blocks + manifest into a chosen folder
//   Package APK -> assemble the Android project for gradlew assembleDebug
//   Make ROM    -> wrap any EE ELF into a bootable test disc image
//
// Every long engine stage reports live progress (hashing / analyzing /
// recompiling / retaining disc / packaging) and can be CANCELLED mid-work;
// retail-size discs (multi-GiB) are streamed with bounded memory, so the
// window never freezes on "loading rom" again. All heavy work runs on a
// worker thread; engine logs and progress stream into the panels through
// message-marshalled sinks. The engine is the exact same code the Linux
// CLI uses (recomp/src/*), linked through apps/win32/bridge.cpp.
//
// Build (cross, from the project root):
//   make win    (see Makefile "win" target)
//
// Legal note: this is a binary-translation research tool. It ships with
// zero copyrighted content; all content is user-provided (e.g. your own
// legal dumps).

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// -------------------------------------------------------- engine bridge ---
extern int pngui_open(const char* path);
extern void pngui_close(void);
extern int pngui_loaded(void);
extern const char* pngui_last_error(void);
extern const char* pngui_path(void);
extern const char* pngui_summary(void);
extern const char* pngui_disc_listing(void);
extern const char* pngui_extract_boot(const char* outpath);
extern const char* pngui_recomp(const char* outdir);
extern const char* pngui_package(const char* projectdir);
extern const char* pngui_make_rom(const char* elfpath, const char* outiso,
                                  const char* volume_id);
extern const char* pngui_profile_get(void);
extern void pngui_profile_set(const char* name);
extern void pngui_set_log_sink(void (*fn)(const char* line));
extern void pngui_set_progress_sink(void (*fn)(const char*, double));
extern void pngui_cancel(void);
extern const char* pngui_version(void);

// ------------------------------------------------------------- constants ---
#define APP_CLASS L"pn_gui_window"
#define APP_TITLE L"pn-hybrid workbench 1.4.0"

enum {
  IDC_TITLE = 100, IDC_SUBTITLE, IDC_PATH, IDC_BROWSE, IDC_LOAD, IDC_DROPHINT,
  IDC_GRP_INFO, IDC_INFO,
  IDC_GRP_ACTIONS,
  IDC_BTN_LIST, IDC_BTN_EXTRACT, IDC_BTN_RECOMP, IDC_BTN_PACKAGE,
  IDC_BTN_MKROM, IDC_BTN_PROFILE, IDC_BTN_CLEAR, IDC_BTN_CANCEL,
  IDC_PROGRESS, IDC_PERCENT,
  IDC_GRP_LOG, IDC_LOG,
  IDC_STATUS, IDC_FOOTNOTE,
};

#define WM_APP_LOG      (WM_APP + 1)  // wparam = strdup'd line (free it)
#define WM_APP_DONE     (WM_APP + 2)  // wparam = ok, lparam = work kind
#define WM_APP_PROGRESS (WM_APP + 3)  // wparam = strdup'd stage, lparam = %%x10000

enum { W_LOAD = 1, W_LIST, W_EXTRACT, W_RECOMP, W_MKROM, W_PACKAGE };

static const COLORREF C_BG      = RGB(24, 25, 29);
static const COLORREF C_PANEL   = RGB(36, 38, 44);
static const COLORREF C_FIELD   = RGB(18, 19, 23);
static const COLORREF C_BORDER  = RGB(56, 59, 67);
static const COLORREF C_TEXT    = RGB(230, 232, 238);
static const COLORREF C_DIM     = RGB(140, 144, 153);
static const COLORREF C_ACCENT  = RGB(86, 144, 214);
static const COLORREF C_ACCENT2 = RGB(120, 172, 238);
static const COLORREF C_OK      = RGB(122, 204, 138);
static const COLORREF C_ERR     = RGB(235, 112, 112);

// -------------------------------------------------------------- globals ----
static HWND g_hwnd;
static HWND g_ctl[128];
static HFONT g_font, g_font_bold, g_font_mono, g_font_title;
static HBRUSH g_br_bg, g_br_panel, g_br_field;
static HANDLE g_thread = NULL;
static volatile LONG g_busy = 0;
static int g_hover_id = 0;
static BOOL g_tracking = FALSE;
static double g_dpi_scale = 1.0;
static wchar_t g_last_recomp_dir[MAX_PATH * 2] = L"";

static struct {
  int kind;
  char a1[MAX_PATH * 3];
  char a2[MAX_PATH * 3];
} g_work;

static const char* g_result;

// DPI-scaled coordinate helper (per-monitor aware process: scale the
// fixed layout so it looks right on 125%/150% displays too).
static int SC(int v) { return (int)(v * g_dpi_scale + 0.5); }

// ---------------------------------------------------------------- helpers --
static wchar_t* utf8_wide(const char* s) {
  int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
  wchar_t* w = (wchar_t*)malloc(sizeof(wchar_t) * (n ? n : 1));
  if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
  if (w && !n) w[0] = 0;
  return w;  // caller frees
}

static char* wide_utf8(const wchar_t* w) {
  int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
  char* s = (char*)malloc(n ? n : 1);
  if (s) WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
  if (s && !n) s[0] = 0;
  return s;  // caller frees
}

static void append_log(const char* line) {
  if (!line) return;
  HWND log = g_ctl[IDC_LOG];
  int len = GetWindowTextLengthW(log);
  // hard cap: keep the tail
  if (len > 400000) {
    wchar_t* keep = (wchar_t*)malloc(sizeof(wchar_t) * (len + 1));
    GetWindowTextW(log, keep, len + 1);
    const wchar_t* tail = keep + (len - 200000);
    SetWindowTextW(log, tail);
    free(keep);
    len = 200000;
  }
  SendMessageW(log, EM_SETSEL, len, len);
  wchar_t* w = utf8_wide(line);
  if (w) { SendMessageW(log, EM_REPLACESEL, FALSE, (LPARAM)w); free(w); }
  SendMessageW(log, EM_REPLACESEL, FALSE, (LPARAM)L"\r\n");
  SendMessageW(log, EM_SCROLLCARET, 0, 0);
}

static void set_status(const wchar_t* s) { SetWindowTextW(g_ctl[IDC_STATUS], s); }

static void set_status_ok(const char* utf8) {
  wchar_t* w = utf8_wide(utf8);
  if (w) { SetWindowTextW(g_ctl[IDC_STATUS], w); free(w); }
}

static void set_info(const char* utf8) {
  wchar_t* w = utf8_wide(utf8 ? utf8 : "");
  SetWindowTextW(g_ctl[IDC_INFO], w ? w : L"");
  free(w);
}

static void set_progress(int pct) {
  SendMessageW(g_ctl[IDC_PROGRESS], PBM_SETPOS, pct, 0);
  wchar_t t[16];
  swprintf(t, 16, L"%d%%", pct);
  SetWindowTextW(g_ctl[IDC_PERCENT], t);
}

// enable/disable the action buttons; Cancel is the inverse (busy only)
static void set_actions_enabled(BOOL on) {
  static const int act[] = {IDC_BROWSE, IDC_LOAD, IDC_BTN_LIST,
                            IDC_BTN_EXTRACT, IDC_BTN_RECOMP, IDC_BTN_PACKAGE,
                            IDC_BTN_MKROM, IDC_BTN_PROFILE};
  for (size_t i = 0; i < sizeof act / sizeof act[0]; i++)
    EnableWindow(g_ctl[act[i]], on && !g_busy ? TRUE : FALSE);
  EnableWindow(g_ctl[IDC_BTN_CLEAR], TRUE);          // always usable
  EnableWindow(g_ctl[IDC_BTN_CANCEL], g_busy ? TRUE : FALSE);
}

// ------------------------------------------------------------ file dialogs --
static BOOL pick_open_file(wchar_t* buf, int cap, const wchar_t* filter,
                           const wchar_t* defext) {
  OPENFILENAMEW ofn;
  memset(&ofn, 0, sizeof ofn);
  ofn.lStructSize = sizeof ofn;
  ofn.hwndOwner = g_hwnd;
  ofn.lpstrFilter = filter;
  ofn.lpstrFile = buf;
  ofn.nMaxFile = cap;
  ofn.lpstrDefExt = defext;
  ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_EXPLORER;
  return GetOpenFileNameW(&ofn);
}

static BOOL pick_save_file(wchar_t* buf, int cap, const wchar_t* filter,
                           const wchar_t* defext) {
  OPENFILENAMEW ofn;
  memset(&ofn, 0, sizeof ofn);
  ofn.lStructSize = sizeof ofn;
  ofn.hwndOwner = g_hwnd;
  ofn.lpstrFilter = filter;
  ofn.lpstrFile = buf;
  ofn.nMaxFile = cap;
  ofn.lpstrDefExt = defext;
  ofn.Flags = OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT | OFN_EXPLORER;
  return GetSaveFileNameW(&ofn);
}

static BOOL pick_folder(wchar_t* buf, int cap, const wchar_t* title) {
  BROWSEINFOW bi;
  memset(&bi, 0, sizeof bi);
  bi.hwndOwner = g_hwnd;
  bi.lpszTitle = title;
  bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
  LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
  if (!pidl) return FALSE;
  BOOL ok = SHGetPathFromIDListW(pidl, buf);
  (void)cap;
  CoTaskMemFree(pidl);
  return ok;
}

// --------------------------------------------------------- worker thread ---
static void gui_log_sink(const char* line) {
  // worker-thread context: marshal to the UI thread
  char* dup = _strdup(line);
  if (dup) PostMessageW(g_hwnd, WM_APP_LOG, (WPARAM)dup, 0);
}

static void gui_progress_sink(const char* stage, double frac) {
  // worker-thread context: marshal (stage, frac) to the UI thread
  char* dup = _strdup(stage ? stage : "");
  if (!dup) return;
  double cl = frac < 0.0 ? 0.0 : (frac > 1.0 ? 1.0 : frac);
  LPARAM l = (LPARAM)(int)(cl * 10000.0);
  PostMessageW(g_hwnd, WM_APP_PROGRESS, (WPARAM)dup, l);
}

static DWORD WINAPI worker(LPVOID unused) {
  (void)unused;
  const char* r = NULL;
  int ok = 0;
  switch (g_work.kind) {
    case W_LOAD:     ok = pngui_open(g_work.a1) == 0;
                     if (ok) r = "loaded";
                     break;
    case W_LIST:      r = pngui_disc_listing(); break;
    case W_EXTRACT:   r = pngui_extract_boot(g_work.a1); break;
    case W_RECOMP:    r = pngui_recomp(g_work.a1); break;
    case W_PACKAGE:   r = pngui_package(g_work.a1); break;
    case W_MKROM:     r = pngui_make_rom(g_work.a1, g_work.a2, NULL); break;
  }
  g_result = r;
  InterlockedExchange(&g_busy, 0);
  PostMessageW(g_hwnd, WM_APP_DONE,
               (WPARAM)((r && *r && (ok || g_work.kind != W_LOAD)) ? 1 : 0),
               (LPARAM)g_work.kind);
  return 0;
}

static BOOL start_work(int kind, const char* a1, const char* a2) {
  if (g_busy) return FALSE;
  if (kind != W_LOAD && kind != W_MKROM && !pngui_loaded()) {
    MessageBoxW(g_hwnd,
                L"Load a ROM / disc image / ELF first (Browse... or drag && drop).",
                L"pn-hybrid", MB_ICONINFORMATION);
    return FALSE;
  }
  g_work.kind = kind;
  snprintf(g_work.a1, sizeof g_work.a1, "%s", a1 ? a1 : "");
  snprintf(g_work.a2, sizeof g_work.a2, "%s", a2 ? a2 : "");
  InterlockedExchange(&g_busy, 1);
  set_actions_enabled(FALSE);
  static const wchar_t* msgs[] = {L"working...",
                                  L"walking the disc...",
                                  L"extracting...",
                                  L"recompiling...",
                                  L"building ROM...",
                                  L"packaging APK..."};
  int idx = kind - W_LOAD;
  set_status(idx >= 0 && idx < 6 ? msgs[idx] : L"working...");
  set_progress(0);
  g_thread = CreateThread(NULL, 0, worker, NULL, 0, NULL);
  if (!g_thread) {
    InterlockedExchange(&g_busy, 0);
    set_actions_enabled(TRUE);
    return FALSE;
  }
  CloseHandle(g_thread);
  g_thread = NULL;
  return TRUE;
}

// ------------------------------------------------------------------ theme --
static LRESULT on_draw_item(HWND hwnd, const DRAWITEMSTRUCT* d) {
  (void)hwnd;
  if (d->CtlType != ODT_BUTTON) return 0;
  wchar_t text[160];
  GetWindowTextW(d->hwndItem, text, 160);
  UINT state = d->itemState;
  BOOL hot = (d->CtlID == g_hover_id);
  BOOL primary = (d->CtlID == IDC_LOAD || d->CtlID == IDC_BTN_RECOMP);
  BOOL danger = (d->CtlID == IDC_BTN_CANCEL);
  BOOL disabled = (state & ODS_DISABLED);
  COLORREF bg = disabled ? RGB(30, 31, 36)
                : (state & ODS_SELECTED) ? (danger ? RGB(180, 84, 84)
                                                   : C_ACCENT2)
                : danger                  ? RGB(120, 58, 58)
                : hot                     ? RGB(52, 56, 65)
                : primary                 ? RGB(44, 62, 96)
                                         : C_PANEL;
  HBRUSH br = CreateSolidBrush(bg);
  FillRect(d->hDC, &d->rcItem, br);
  DeleteObject(br);
  HPEN pen = CreatePen(PS_SOLID, 1, disabled ? C_BORDER
                             : danger    ? RGB(180, 84, 84)
                             : primary   ? C_ACCENT
                             : (state & ODS_FOCUS) ? C_ACCENT2
                                                   : C_BORDER);
  HGDIOBJ op = SelectObject(d->hDC, pen);
  Rectangle(d->hDC, d->rcItem.left, d->rcItem.top, d->rcItem.right,
            d->rcItem.bottom);
  SelectObject(d->hDC, op);
  DeleteObject(pen);
  SetBkMode(d->hDC, TRANSPARENT);
  SetTextColor(d->hDC, disabled ? RGB(96, 100, 108)
              : (hot || (state & ODS_SELECTED) || primary || danger)
                  ? RGB(240, 244, 252)
                  : C_TEXT);
  RECT rc = d->rcItem;
  rc.top += 1;
  HFONT f = (HFONT)SendMessageW(d->hwndItem, WM_GETFONT, 0, 0);
  HGDIOBJ of = SelectObject(d->hDC, f ? f : g_font);
  DrawTextW(d->hDC, text, -1, &rc,
            DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
  SelectObject(d->hDC, of);
  return TRUE;
}

static LRESULT on_ctl_color(HWND hwnd, HDC hdc, HWND ctl) {
  (void)hwnd;
  int id = GetDlgCtrlID(ctl);
  WCHAR cls[64];
  GetClassNameW(ctl, cls, 64);
  if (!wcscmp(cls, L"EDIT")) {
    SetTextColor(hdc, C_TEXT);
    SetBkColor(hdc, C_FIELD);
    return (LRESULT)g_br_field;
  }
  if (!wcscmp(cls, L"STATIC")) {
    if (id == IDC_TITLE) SetTextColor(hdc, C_TEXT);
    else if (id == IDC_SUBTITLE) SetTextColor(hdc, C_DIM);
    else if (id == IDC_PERCENT) SetTextColor(hdc, C_ACCENT2);
    else if (id == IDC_STATUS) SetTextColor(hdc, C_ACCENT2);
    else if (id == IDC_FOOTNOTE) SetTextColor(hdc, C_DIM);
    else if (id == IDC_DROPHINT) SetTextColor(hdc, C_DIM);
    else SetTextColor(hdc, C_DIM);  // group labels
    SetBkMode(hdc, TRANSPARENT);
    return (LRESULT)GetStockObject(NULL_BRUSH);
  }
  return 0;
}

// --------------------------------------------------------------- actions --
static void do_load(const char* path) {
  if (!path || !*path) return;
  char msg[1024];
  snprintf(msg, sizeof msg, "loading %s ...", path);
  append_log(msg);
  pngui_close();
  set_info("");
  start_work(W_LOAD, path, NULL);
}

static void on_done(WPARAM ok, LPARAM kind) {
  set_actions_enabled(TRUE);
  if (kind == W_LOAD) {
    if (ok) {
      const char* s = pngui_summary();
      set_info(s);
      char st[512];
      snprintf(st, sizeof st, "loaded: %s (profile %s)", pngui_path(),
               pngui_profile_get());
      wchar_t* w = utf8_wide(st);
      set_status(w ? w : L"loaded");
      free(w);
      set_progress(100);
    } else {
      const char* err = pngui_last_error();
      char e[1200];
      snprintf(e, sizeof e, "[error] %s", err);
      append_log(e);
      set_info(err);
      set_status(L"load failed");
      set_progress(0);
    }
    return;
  }
  if (g_result && *g_result) {
    append_log(g_result);
    set_status_ok(g_result);
    set_progress(100);
  } else {
    const char* err = pngui_last_error();
    char e[1200];
    snprintf(e, sizeof e, "[error] %s", err && *err ? err : "unknown failure");
    append_log(e);
    set_status(L"failed (see console)");
    set_progress(0);
  }
}

static void on_browse(void) {
  static wchar_t buf[MAX_PATH * 2] = L"";
  if (!pick_open_file(
          buf, MAX_PATH * 2,
          L"PS2 disc images (*.iso;*.bin;*.img;*.mdf;*.nrg;*.gz;*.cue)\0"
          L"*.iso;*.bin;*.img;*.mdf;*.nrg;*.gz;*.cue\0"
          L"EE ELF executables (*.elf)\0*.elf\0All files (*.*)\0*.*\0",
          L"iso"))
    return;
  SetWindowTextW(g_ctl[IDC_PATH], buf);
  char* p = wide_utf8(buf);
  if (p) { do_load(p); free(p); }
}

static void on_list(void) { start_work(W_LIST, NULL, NULL); }

static void on_extract(void) {
  static wchar_t buf[MAX_PATH * 2] = L"BOOT.ELF";
  if (!pick_save_file(buf, MAX_PATH * 2, L"ELF (*.elf)\0*.elf\0All\0*.*\0",
                      L"elf"))
    return;
  char* p = wide_utf8(buf);
  if (p) { start_work(W_EXTRACT, p, NULL); free(p); }
}

static void on_recomp(void) {
  wchar_t buf[MAX_PATH * 2] = L"";
  if (*g_last_recomp_dir)
    lstrcpynW(buf, g_last_recomp_dir, MAX_PATH * 2);
  if (!pick_folder(buf, MAX_PATH * 2,
                   L"Choose the output directory for the ARM64 project"))
    return;
  lstrcpynW(g_last_recomp_dir, buf, MAX_PATH * 2);
  char* p = wide_utf8(buf);
  if (p) { start_work(W_RECOMP, p, NULL); free(p); }
}

static void on_package(void) {
  if (!pngui_loaded()) {
    MessageBoxW(g_hwnd,
                 L"Load a disc / ELF first, then Recompile... into an output "
                 L"folder - Package APK turns that folder into the Android "
                 L"project.",
                 L"pn-hybrid", MB_ICONINFORMATION);
    return;
  }
  wchar_t buf[MAX_PATH * 2] = L"";
  if (*g_last_recomp_dir)
    lstrcpynW(buf, g_last_recomp_dir, MAX_PATH * 2);
  if (!pick_folder(buf, MAX_PATH * 2,
                   L"Select the folder written by Recompile... (contains "
                   L"pn_blocks.s)"))
    return;
  char* p = wide_utf8(buf);
  if (p) { start_work(W_PACKAGE, p, NULL); free(p); }
}

static void on_mkrom(void) {
  static wchar_t elfb[MAX_PATH * 2] = L"";
  if (!pick_open_file(elfb, MAX_PATH * 2,
                      L"EE ELF executables (*.elf)\0*.elf\0All (*.*)\0*.*\0",
                      L"elf"))
    return;
  wchar_t isob[MAX_PATH * 2] = L"testrom.iso";
  if (!pick_save_file(isob, MAX_PATH * 2,
                      L"Disc image (*.iso)\0*.iso\0All\0*.*\0", L"iso"))
    return;
  char* e = wide_utf8(elfb);
  char* i = wide_utf8(isob);
  if (e && i) start_work(W_MKROM, e, i);
  free(e); free(i);
}

static void on_cancel(void) {
  if (!g_busy) return;
  pngui_cancel();
  set_status(L"cancelling...");
  EnableWindow(g_ctl[IDC_BTN_CANCEL], FALSE);
}

static void on_profile(void) {
  const char* cur = pngui_profile_get();
  const char* next = !strcmp(cur, "research") ? "compat"
                    : !strcmp(cur, "compat")  ? "max-native"
                                              : "research";
  pngui_profile_set(next);
  wchar_t cap[64];
  swprintf(cap, 64, L"Profile: %S", next);
  SetWindowTextW(g_ctl[IDC_BTN_PROFILE], cap);
  char msg[128];
  snprintf(msg, sizeof msg, "profile switched to '%s'", next);
  append_log(msg);
  // re-open with the new profile if something is loaded
  if (pngui_loaded()) do_load(pngui_path());
}

// ------------------------------------------------------------- windowing --
static void create_controls(HWND p) {
  struct {
    int id;
    const wchar_t* cls;
    const wchar_t* text;
    DWORD style;
    int x, y, w, h;      // base 96-DPI coordinates, scaled by SC()
    DWORD exstyle;
  } C[] = {
    {IDC_TITLE, L"STATIC", L"pn-hybrid workbench",
     WS_CHILD | WS_VISIBLE | SS_LEFTNOWORDWRAP, 16, 12, 400, 30, 0},
    {IDC_SUBTITLE, L"STATIC",
     L"PS2 EE static recompiler (MIPS III -> ARM64) + fallback cores",
     WS_CHILD | WS_VISIBLE | SS_LEFTNOWORDWRAP, 16, 42, 520, 18, 0},
    {IDC_FOOTNOTE, L"STATIC",
     L"v1.4.0 - GPL-3.0 - research tool - user-provided content only",
     WS_CHILD | WS_VISIBLE | SS_RIGHT, 560, 16, 364, 18, 0},

    {IDC_PATH, L"EDIT", L"",
     WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 16, 72, 588, 26,
     WS_EX_CLIENTEDGE},
    {IDC_BROWSE, L"BUTTON", L"Browse...",
     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 612, 70, 100, 30, 0},
    {IDC_LOAD, L"BUTTON", L"Load",
     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 720, 70, 100, 30, 0},
    {IDC_DROPHINT, L"STATIC",
     L"drop a PS2 disc image (ISO / BIN+CUE / NRG / gz) or EE ELF anywhere in this window",
     WS_CHILD | WS_VISIBLE | SS_LEFTNOWORDWRAP, 16, 104, 880, 18, 0},

    {IDC_GRP_INFO, L"BUTTON", L"image  -  boot chain  -  analysis",
     WS_CHILD | WS_VISIBLE | BS_GROUPBOX, 12, 126, 916, 192, 0},
    {IDC_INFO, L"EDIT", L"",
     WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_MULTILINE | ES_READONLY |
     ES_AUTOVSCROLL | WS_VSCROLL, 24, 148, 892, 160, WS_EX_CLIENTEDGE},

    {IDC_GRP_ACTIONS, L"BUTTON", L"actions",
     WS_CHILD | WS_VISIBLE | BS_GROUPBOX, 12, 324, 916, 96, 0},
    {IDC_BTN_LIST, L"BUTTON", L"Disc listing",
     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 24, 344, 130, 30, 0},
    {IDC_BTN_EXTRACT, L"BUTTON", L"Extract boot ELF...",
     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 162, 344, 170, 30, 0},
    {IDC_BTN_RECOMP, L"BUTTON", L"Recompile ARM64...",
     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 340, 344, 170, 30, 0},
    {IDC_BTN_PACKAGE, L"BUTTON", L"Package APK...",
     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 518, 344, 150, 30, 0},
    {IDC_BTN_MKROM, L"BUTTON", L"Make test ROM...",
     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 676, 344, 150, 30, 0},
    {IDC_BTN_PROFILE, L"BUTTON", L"Profile: research",
     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 24, 380, 170, 30, 0},
    {IDC_BTN_CLEAR, L"BUTTON", L"Clear log",
     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 202, 380, 110, 30, 0},
    {IDC_BTN_CANCEL, L"BUTTON", L"Cancel",
     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 322, 380, 110, 30, 0},

    {IDC_PROGRESS, PROGRESS_CLASSW, L"",
     WS_CHILD | WS_VISIBLE | PBS_SMOOTH, 16, 432, 780, 18, 0},
    {IDC_PERCENT, L"STATIC", L"0%",
     WS_CHILD | WS_VISIBLE | SS_RIGHT, 806, 431, 118, 20, 0},

    {IDC_GRP_LOG, L"BUTTON", L"console",
     WS_CHILD | WS_VISIBLE | BS_GROUPBOX, 12, 458, 916, 176, 0},
    {IDC_LOG, L"EDIT", L"",
     WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_MULTILINE | ES_READONLY |
     ES_AUTOVSCROLL | WS_VSCROLL | ES_WANTRETURN, 24, 480, 892, 144,
     WS_EX_CLIENTEDGE},

    {IDC_STATUS, L"STATIC", L"ready - drop a disc image / ELF here",
     WS_CHILD | WS_VISIBLE | SS_LEFTNOWORDWRAP, 16, 640, 896, 20, 0},
  };
  for (size_t i = 0; i < sizeof C / sizeof C[0]; i++) {
    g_ctl[C[i].id] = CreateWindowExW(
        C[i].exstyle, C[i].cls, C[i].text, C[i].style,
        SC(C[i].x), SC(C[i].y), SC(C[i].w), SC(C[i].h),
        p, (HMENU)(INT_PTR)C[i].id, GetModuleHandleW(NULL), NULL);
    HFONT f = g_font;
    if (C[i].id == IDC_TITLE) f = g_font_title;
    else if (C[i].id == IDC_SUBTITLE || C[i].id == IDC_FOOTNOTE ||
             C[i].id == IDC_DROPHINT)
      f = g_font;
    else if (C[i].id == IDC_INFO || C[i].id == IDC_LOG) f = g_font_mono;
    SendMessageW(g_ctl[C[i].id], WM_SETFONT, (WPARAM)f, TRUE);
  }
  // progress bar theme
  SendMessageW(g_ctl[IDC_PROGRESS], PBM_SETBARCOLOR, 0, (LPARAM)C_ACCENT);
  SendMessageW(g_ctl[IDC_PROGRESS], PBM_SETBKCOLOR, 0, (LPARAM)C_FIELD);
  SendMessageW(g_ctl[IDC_PROGRESS], PBM_SETRANGE, 0, MAKELPARAM(0, 100));
  set_actions_enabled(TRUE);
}

static LRESULT CALLBACK wnd_proc(HWND p, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_CREATE:
      create_controls(p);
      DragAcceptFiles(p, TRUE);
      pngui_set_log_sink(gui_log_sink);
      pngui_set_progress_sink(gui_progress_sink);
      append_log(pngui_version());
      append_log("engine: MIPS III (EE) -> ARM64 static translation, "
                 "hybrid fallback classification");
      append_log("retail discs stream with bounded memory - progress is "
                 "live and every job is cancellable");
      return 0;

    case WM_COMMAND: {
      int id = LOWORD(w);
      if (id == IDC_BROWSE) on_browse();
      else if (id == IDC_LOAD) {
        wchar_t buf[MAX_PATH * 2];
        GetWindowTextW(g_ctl[IDC_PATH], buf, MAX_PATH * 2);
        char* pth = wide_utf8(buf);
        if (pth) { do_load(pth); free(pth); }
      } else if (id == IDC_BTN_LIST) on_list();
      else if (id == IDC_BTN_EXTRACT) on_extract();
      else if (id == IDC_BTN_RECOMP) on_recomp();
      else if (id == IDC_BTN_PACKAGE) on_package();
      else if (id == IDC_BTN_MKROM) on_mkrom();
      else if (id == IDC_BTN_PROFILE) on_profile();
      else if (id == IDC_BTN_CLEAR) SetWindowTextW(g_ctl[IDC_LOG], L"");
      else if (id == IDC_BTN_CANCEL) on_cancel();
      else if (id == 1) SendMessageW(p, WM_CLOSE, 0, 0);      // File->Exit
      else if (id == 2) on_mkrom();                           // File->Make ROM
      else if (id == 3) on_browse();                          // File->Open
      else if (id == 4)                                        // Help->About
        MessageBoxW(p,
                    L"pn-hybrid 1.4.0 ROM workbench\n\n"
                    L"Hybrid PS2 EE static recompiler (MIPS III -> ARM64) "
                    L"with open-source fallback cores.\n\n"
                    L"Accepts: ISO9660 of any size (streamed), gzipped "
                    L"ISO, raw 2352-sector BIN/CUE/IMG/MDF, NRG, EE ELF, "
                    L"raw BIN.\n\n"
                    L"Long jobs report live progress and can be cancelled. "
                    L"Retail-size discs are streamed with bounded memory.\n\n"
                    L"No copyrighted content is bundled; all content is "
                    L"user-provided (use your own legal dumps).\n\n"
                    L"GPL-3.0-or-later.",
                    L"about pn-hybrid", MB_ICONINFORMATION);
      return 0;
    }

    case WM_APP_LOG:
      append_log((const char*)w);
      free((void*)w);
      return 0;

    case WM_APP_PROGRESS: {
      const char* st = (const char*)w;
      int pct = (int)l / 100;
      if (pct > 100) pct = 100;
      wchar_t txt[192];
      wchar_t* wst = utf8_wide(st);
      swprintf(txt, 192, L"%s - %d%%", wst ? wst : L"", pct);
      free(wst);
      set_status(txt);
      set_progress(pct);
      free((void*)w);
      return 0;
    }

    case WM_APP_DONE:
      on_done(w, l);
      return 0;

    case WM_DRAWITEM: return on_draw_item(p, (const DRAWITEMSTRUCT*)l);

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
      return on_ctl_color(p, (HDC)w, (HWND)l);

    case WM_MOUSEMOVE: {
      TRACKMOUSEEVENT tme = {sizeof tme, TME_LEAVE, p, 0};
      if (!g_tracking) { TrackMouseEvent(&tme); g_tracking = TRUE; }
      POINT pt = {LOWORD(l), HIWORD(l)};
      int hover = 0;
      static const int btns[] = {IDC_BROWSE, IDC_LOAD, IDC_BTN_LIST,
                                 IDC_BTN_EXTRACT, IDC_BTN_RECOMP,
                                 IDC_BTN_PACKAGE, IDC_BTN_MKROM,
                                 IDC_BTN_PROFILE, IDC_BTN_CLEAR,
                                 IDC_BTN_CANCEL};
      for (size_t i = 0; i < sizeof btns / sizeof btns[0]; i++) {
        RECT rc;
        GetClientRect(g_ctl[btns[i]], &rc);
        MapWindowPoints(g_ctl[btns[i]], p, (LPPOINT)&rc, 2);
        if (PtInRect(&rc, pt)) { hover = btns[i]; break; }
      }
      if (hover != g_hover_id) {
        int old = g_hover_id;
        g_hover_id = hover;
        if (old) InvalidateRect(g_ctl[old], NULL, TRUE);
        if (hover) InvalidateRect(g_ctl[hover], NULL, TRUE);
      }
      return 0;
    }

    case WM_MOUSELEAVE:
      if (g_hover_id) { int old = g_hover_id; g_hover_id = 0;
                        InvalidateRect(g_ctl[old], NULL, TRUE); }
      g_tracking = FALSE;
      return 0;

    case WM_DROPFILES: {
      wchar_t buf[MAX_PATH * 2] = L"";
      HDROP drop = (HDROP)w;
      if (DragQueryFileW(drop, 0, buf, MAX_PATH * 2)) {
        SetWindowTextW(g_ctl[IDC_PATH], buf);
        char* pth = wide_utf8(buf);
        if (pth) { do_load(pth); free(pth); }
      }
      DragFinish(drop);
      return 0;
    }

    case WM_SETCURSOR:
      if (g_busy) { SetCursor(LoadCursorW(NULL, IDC_WAIT)); return TRUE; }
      break;

    case WM_GETMINMAXINFO: {
      MINMAXINFO* mmi = (MINMAXINFO*)l;
      mmi->ptMinTrackSize.x = SC(956);
      mmi->ptMinTrackSize.y = SC(724);
      return 0;
    }

    case WM_ERASEBKGND:
      return 1;

    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC hdc = BeginPaint(p, &ps);
      FillRect(hdc, &ps.rcPaint, g_br_bg);
      EndPaint(p, &ps);
      return 0;
    }

    case WM_DESTROY:
      pngui_set_log_sink(NULL);
      pngui_set_progress_sink(NULL);
      pngui_close();
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(p, m, w, l);
}

// dark title bar on Windows 10 1809+ / 11 (best effort, no hard dep)
static void apply_dark_titlebar(HWND hwnd) {
  HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
  if (!dwm) return;
  typedef HRESULT (WINAPI *Fn)(HWND, DWORD, const void*, DWORD);
  Fn sa = (Fn)(void*)GetProcAddress(dwm, "DwmSetWindowAttribute");
  if (sa) {
    BOOL dark = TRUE;
    sa(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
  }
  FreeLibrary(dwm);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmd, int show) {
  (void)prev; (void)cmd;

  // per-monitor crisp layout: scale the fixed design to the actual DPI
  SetProcessDPIAware();
  {
    HDC dc = GetDC(NULL);
    int dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(NULL, dc);
    if (dpi > 0) g_dpi_scale = dpi / 96.0;
    if (g_dpi_scale < 1.0) g_dpi_scale = 1.0;
  }
  OleInitialize(NULL);
  INITCOMMONCONTROLSEX icc = {sizeof icc, ICC_WIN95_CLASSES | ICC_BAR_CLASSES};
  InitCommonControlsEx(&icc);

  int fh = (int)(13 * g_dpi_scale + 0.5);
  g_font = CreateFontW(-fh, 0, 0, 0, FW_NORMAL, 0, 0, 0,
                       DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
  g_font_bold = CreateFontW(-(int)(15 * g_dpi_scale + 0.5), 0, 0, 0,
                            FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                            L"Segoe UI");
  g_font_title = CreateFontW(-(int)(21 * g_dpi_scale + 0.5), 0, 0, 0,
                             FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                             L"Segoe UI");
  g_font_mono = CreateFontW(-fh, 0, 0, 0, FW_NORMAL, 0, 0, 0,
                            DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY,
                            FIXED_PITCH | FF_MODERN, L"Consolas");
  g_br_bg = CreateSolidBrush(C_BG);
  g_br_panel = CreateSolidBrush(C_PANEL);
  g_br_field = CreateSolidBrush(C_FIELD);

  WNDCLASSW wc = {0};
  wc.lpfnWndProc = wnd_proc;
  wc.hInstance = inst;
  wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
  wc.hIcon = LoadIconW(NULL, IDI_APPLICATION);
  wc.hbrBackground = g_br_bg;
  wc.lpszClassName = APP_CLASS;
  RegisterClassW(&wc);

  RECT wr = {0, 0, SC(940), SC(664)};
  DWORD wstyle = WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME & ~WS_MAXIMIZEBOX;
  AdjustWindowRect(&wr, wstyle, TRUE);
  g_hwnd = CreateWindowExW(0, APP_CLASS, APP_TITLE,
                           (WS_OVERLAPPEDWINDOW & ~WS_THICKFRAME &
                            ~WS_MAXIMIZEBOX) | WS_VISIBLE,
                           CW_USEDEFAULT, CW_USEDEFAULT,
                           wr.right - wr.left, wr.bottom - wr.top,
                           NULL, NULL, inst, NULL);
  apply_dark_titlebar(g_hwnd);

  HMENU menu = CreateMenu();
  HMENU file = CreateMenu();
  AppendMenuW(file, MF_STRING, 3, L"&Open ROM / ELF...\tCtrl+O");
  AppendMenuW(file, MF_STRING, 2, L"&Make test ROM...");
  AppendMenuW(file, MF_SEPARATOR, 0, NULL);
  AppendMenuW(file, MF_STRING, 1, L"E&xit");
  AppendMenuW(menu, MF_POPUP, (UINT_PTR)file, L"&File");
  HMENU help = CreateMenu();
  AppendMenuW(help, MF_STRING, 4, L"&About pn-hybrid");
  AppendMenuW(menu, MF_POPUP, (UINT_PTR)help, L"&Help");
  SetMenu(g_hwnd, menu);

  ShowWindow(g_hwnd, show);
  UpdateWindow(g_hwnd);

  // optional: a path passed on the command line loads immediately
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (argv && argc >= 2) {
    char* p = wide_utf8(argv[1]);
    if (p) { SetWindowTextW(g_ctl[IDC_PATH], argv[1]); do_load(p); free(p); }
  }
  LocalFree(argv);

  MSG msg;
  while (GetMessageW(&msg, NULL, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }

  pngui_set_log_sink(NULL);
  pngui_set_progress_sink(NULL);
  pngui_close();
  OleUninitialize();
  return (int)msg.wParam;
}
