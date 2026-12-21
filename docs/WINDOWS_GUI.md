# pn-gui — the Windows ROM workbench

`pn-gui.exe` is the single-file Windows x64 GUI front-end of pn-hybrid 1.4.0.
It embeds the **exact same recompiler engine** as the Linux CLI (the
`recomp/src` library, linked through `apps/win32/bridge.cpp`), so a ROM
dropped on the window gets the identical analysis, disc parsing and ARM64
emission the `pnrecomp` CLI performs.

```
Build:    make win            (needs the mingw-w64 cross toolchain)
Output:   build/win/pn-gui.exe      (GUI, static, no DLL dependencies)
          build/win/pnrecomp.exe    (full CLI, static, embedded SQLite)
```

## What it does

| Control | Action |
| --- | --- |
| Browse… / drag & drop | pick a ROM / disc image / EE ELF (`.iso .bin .img .mdf .nrg .gz .cue .elf`) |
| Load | format detection, disc mount, SYSTEM.CNF boot-chain parse, static analysis with native/fallback classification |
| Disc listing | recursive ISO9660 directory walk of the mounted image |
| Extract boot ELF… | pulls the BOOT2 executable out of the image (copies the file for plain ELF input) |
| Recompile ARM64… | emits `pn_blocks.s` + `manifest.json` (+ retained `disc/game.iso`) into a chosen folder |
| Package APK… | turns that folder into the ready-to-build Android project (`gradlew assembleDebug`); uses the `apps` template shipped next to the exe. Retail discs are split into 256 MiB parts inside APK assets and re-merged (sha256-verified) by the app on first launch |
| Make test ROM… | wraps any EE ELF into a bootable minimal disc image (`pnrecomp iso build`) |
| Cancel | aborts the running job at the next progress tick (cooperative, engine-checked) |
| Profile | switches research / compat / max-native and reloads |

## The 1.3.1 workbench rewrite

The 1.2 GUI froze on retail-size dumps: the engine read the whole image
into RAM and hashed it there, so a multi-GiB `gungrave.iso`-style file meant
minutes of silence, a "loading rom…" line and an unresponsive window. 1.3.1
fixes the class, not the symptom:

- **Streamed retail discs (bounded memory).** Images above 128 MiB are
  never read into RAM whole: SHA-256 is computed in 1 MiB chunks with
  progress, the ISO9660 layer reads sectors through a file-backed source
  (`pn_disc_host_read_file`), only the boot ELF is resident, and disc
  retention copies the normalized image disk-to-disk. A 1.2 GiB image
  loads + hashes + analyzes in ~5 s using ~37 MiB of RAM (measured in the
  host suite, `test_streamed_disc`, and E2E CLI runs).
- **Live progress for every long stage.** `hashing input`, `analyzing`,
  `recompiling` and `retaining disc` all report (stage, 0…100%) through a
  message-marshalled sink into the progress bar; the status line always
  tells you what is happening instead of a frozen "loading rom".
- **Cooperative Cancel.** The engine checks the cancel flag at every
  progress tick and unwinds promptly (the unit suite proves a mid-hash
  cancel aborts cleanly).
- **Professional shell.** Dark title bar (DWM), per-monitor-DPI-aware
  scaling of the fixed layout, grouped actions (recomp / package APK),
  accent-highlighted primary buttons, drop hint, and a console that keeps
  the last 400 KB of engine log.
- **Package APK…** on the workbench: the same packaging the CLI
  performs, with the honest retail rule — discs above 1 GiB are NOT
  embedded into APK assets (zip64/aapt limits, device RAM); the project
  writes `disc.json` with the on-device streaming path instead.

gzip-compressed retail ISOs above 128 MiB are rejected with a clear
"gunzip to plain .iso first" message (plain ISOs of any size stream);
small `.iso.gz` homebrew images keep working in memory as before.

All heavy work runs on a worker thread; the UI stays responsive and
every job can be cancelled. The exe ships with **zero content**: every
binary it touches is user-provided (e.g. your own legal dumps).

## Building

Two one-time provisions (both root-less, `apt-get download` + `dpkg -x`):

```sh
scripts/setup-mingw-toolchain.sh       # mingw-w64 GCC 14.2
                                       # default install: third_party/mingw
tools/fetch-win-deps.sh                # SQLite amalgamation + miniz -> third_party/win-dl
                                       # (SHA-256 pinned, TOFU like fetch-toolchain.sh)
make win
```

Windows-only vendored components (fetched, not distributed in the source
zip):

- **SQLite amalgamation 3.55.0** (public domain) — the DB backend of
  `pnrecomp.exe`. Linux builds keep using the system `libsqlite3`.
- **miniz 3.0.2** (MIT) — `.gz` disc-input decompression in the Windows
  build (Linux uses system zlib). The gzip CRC32/ISIZE trailer is verified.

The `win` Makefile target links both exes fully static
(`-static -static-libgcc -static-libstdc++`), so the result runs on any
x64 Windows 7+ with no runtime dependencies — verified imports are only
`kernel32 user32 gdi32 comdlg32 shell32 ole32 comctl32 msvcrt`.

## Portability notes

- The engine's POSIX surface is tiny: two-argument `mkdir` is shimmed
  (`pn_mkdir()` in `pn/pn.hpp`), and the weak host stubs live in
  `pn/host_stubs.hpp` (PE/COFF has no ELF-style weak-definition merging,
  so hosted tools use strong definitions on Windows).
- Engine paths are byte strings; non-ASCII filenames rely on the active
  code page in `fopen` (ASCII paths are unaffected).
- Generated ARM64 blocks still need a real aarch64 backend to execute;
  on Windows, assemble/link via the Peanuts toolchain
  (`pnrecomp package DIR --target native`) or the Linux build.

## Testing status

- Engine parity: the shared sources pass the full host suite
  (304 checks, including the streamed-retail-disc test with live progress
  and cancel) and the E2E oracle comparison (322 checks under
  qemu-aarch64) on Linux.
- The Windows binaries are cross-built with the identical engine objects;
  PE structure, subsystem and static imports are verified with the cross
  binutils. (No wine/Windows execution is performed in the CI sandbox.)
