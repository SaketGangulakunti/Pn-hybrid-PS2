# pn-hybrid — Hybrid PS2 EE Static Recompiler + Emulator

A production-grade, self-contained development and research environment that
statically recompiles the **Emotion Engine CPU (EE)** of legally obtained
PS2 binaries into native **ARM64** code, and executes everything the
recompiler cannot deterministically translate on open-source emulation
fallback cores — with dynamic switching between the two, bit-exact state
transfer at the seam, and a fully automated output pipeline producing
native ARM64 executables or Android APKs.

Strictly for hardware-behavior research, binary-translation studies and
system-architecture experimentation. **No copyrighted game content is
included, produced or distributed.** Users supply their own legally obtained
binaries and source the open-source cores themselves.

## Proven, not assumed

The pipeline is verified end-to-end in this repository:

```
synthetic PS2 fixture (93 instructions, full native ISA coverage)
  -> recompile to ARM64
  -> assemble + link with a real aarch64 toolchain
  -> execute under qemu-aarch64
  -> require BIT-IDENTICAL results with the reference-interpreter oracle
```

`scripts/run-e2e.sh` runs this on every build. Current status:
**322 checks, 0 failures**, including:

| verification | result |
|---|---|
| full native fixture (ALU/shifts/mult/div/loads/stores/LQ/SQ/calls/branch-likely) | mailbox bit-identical, 0 fallback dispatches |
| hybrid fixture (COP1 float block mid-program) | mailbox bit-identical; fallback block executed by the interpreter core with seamless state transfer back to native |
| **disc-boot fixture** (same program wrapped in an ISO9660 image: SYSTEM.CNF -> BOOT2 ELF -> recomp -> native execution) | mailbox bit-identical with the bare-ELF oracle; generated ARM64 blocks byte-identical |
| proper-image formats: raw 2352 Mode1 / Mode2 Form1 (+pregap), gzip ISO, NRG header, multi-extent files | all load, boot-chain and first instruction verified; raw dumps normalized to plain 2048 images on packaging |
| PS1 / UDF-only / little-endian-ELF (IRX) inputs | rejected with actionable messages; PS1 discs stay readable via `pnrecomp iso info` |
| disc retention (`recomp` -> `package` -> APK assets -> `pnrt_install_disc`) | byte-identical image through the whole chain; runtime VFS serves the boot chain on the Android side |
| **streamed retail discs** (>128 MiB: chunked SHA-256, file-backed ISO9660 reader, disk-to-disk retention, live progress + cooperative cancel) | 1.2 GiB image: load+hash+analyze in ~5 s at ~37 MiB RAM; cancel aborts mid-hash; analysis identical to the compact image |
| **register-cache integrity regression** (HBRW_0009: MADDU/MULTU1 used to zero-extend cached 64-bit slots in place) | fixed + locked into the retail fixture and the 128-disc corpus, both bit-identical under qemu |
| compat DB (SQLite) | schema, upserts, bbots, run records, exports |
| real-image smoke: FreeDVDBoot (GPL-3.0) hybrid ISO9660+UDF master | mounts, recursive walk, byte-identical `extract`/`cat` round-trip |
| Windows cross build (`make win`) | `pn-gui.exe` + `pnrecomp.exe`, fully static, engine-identical objects |

## Quick start

```sh
make -j$(nproc)                 # host tooling (g++ + libsqlite3-dev + zlib)
./scripts/run-e2e.sh            # provisions an aarch64 toolchain if needed,
                                # then proves native-vs-oracle equivalence

./build/pnrecomp analyze GAME.elf --json
./build/pnrecomp recomp  GAME.iso -o out/research   # disc images work too
./build/pnrecomp iso info GAME.iso                 # layout + boot chain
./build/pnrecomp iso build GAME.elf -o testrom.iso  # wrap an ELF into a ROM
./build/pnrecomp package out/research --target apk   # -> out/research/package-apk
cd out/research/package-apk && ./gradlew assembleDebug
adb install app/build/outputs/apk/debug/app-debug.apk
```

The disc image is embedded in the APK (whole up to 1 GiB, split into
256 MiB sha256-manifested parts above that). The app merges the parts on
**first launch**, verifies each one, installs the image and boots - the
status overlay shows every step on screen.

Windows exe with a GUI (cross-built from the same tree):

```sh
scripts/setup-mingw-toolchain.sh    # mingw-w64 GCC 14.2 (no root needed)
tools/fetch-win-deps.sh             # SQLite amalgamation + miniz (pinned)
make win                            # -> build/win/pn-gui.exe + pnrecomp.exe
```

Drop any supported image on the window to load it: detection, disc
boot-chain parse, analysis, disc listing, boot-ELF extraction, ARM64
recompilation, APK packaging and test-ROM building are all one click —
with live progress, a Cancel button and **bounded-memory streaming for
retail-size discs** (a 1.2 GiB image loads in ~5 s at ~37 MiB RAM
instead of freezing the window)
([docs/WINDOWS_GUI.md](docs/WINDOWS_GUI.md)).

For the fully self-contained, offline "Peanuts Native" bundle
(SDK + NDK + Gradle + aarch64 toolchain + Vulkan layers + cores):

```sh
tools/fetch-toolchain.sh     # once, online: downloads + hashes everything
tools/make-peanuts-zip.sh    # assembles the offline ZIP
```

## Components

| area | location |
|---|---|
| EE static recompiler (MIPS III → ARM64) | `recomp/` |
| hybrid runtime + dispatcher + unified memory | `runtime/` |
| reference interpreter (fallback core + oracle) | `runtime/pn_interp.c` |
| single shared ISA decoder | `runtime/pn_decode.c`, `runtime/include/pnrt/pn_isa.h` |
| canonical ISO9660 disc layer (proper images + runtime VFS) | `runtime/pn_disc.c`, `runtime/include/pnrt/pn_disc.h` |
| CLI (`analyze/recomp/package/run-fallback/report/db/iso/batch`) | `tools/pnrecomp.cpp` |
| Qt6 GUI (wizard, dashboard, fallback visualizer, DB browser) | `apps/qt/` |
| Windows GUI workbench (single-file `pn-gui.exe`) | `apps/win32/` |
| Android app (APK, Vulkan GS surface, touch controls, upscaler, MSAA) | `apps/android/` |
| Play! fallback adapter (user-sourced core) | `adapters/play/` |
| compatibility database schema + verified seed | `compat/` |
| tests + synthetic fixtures + E2E verifier | `tests/`, `scripts/run-e2e.sh` |
| toolchain manifest + offline bundle | `tools/` |

## Documentation

- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) — system design
- [docs/DISC_PIPELINE.md](docs/DISC_PIPELINE.md) — proper disc images, disc retention, runtime disc VFS
- [docs/RECOMPILER_INTERNALS.md](docs/RECOMPILER_INTERNALS.md) — translation pipeline
- [docs/BUILD.md](docs/BUILD.md) — build paths (Makefile / CMake / NDK)
- [docs/CLI_REFERENCE.md](docs/CLI_REFERENCE.md) — every CLI command
- [docs/WINDOWS_GUI.md](docs/WINDOWS_GUI.md) — the `pn-gui.exe` ROM workbench
- [docs/DATABASE.md](docs/DATABASE.md) — compat DB ("bbots")
- [docs/ANDROID.md](docs/ANDROID.md) — APK + renderer + touch controls
- [docs/PEANUTS.md](docs/PEANUTS.md) — the self-contained bundle
- [docs/ADAPTERS.md](docs/ADAPTERS.md) — Play! integration
- [docs/LICENSING.md](docs/LICENSING.md) / [docs/LEGAL.md](docs/LEGAL.md)

## Legal

GPL-3.0-or-later. Research tool. No game content. No BIOS images. See
[docs/LEGAL.md](docs/LEGAL.md).
