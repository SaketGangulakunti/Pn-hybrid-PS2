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
**407 checks, 0 failures** (78 host checks + E2E), including:

| verification | result |
|---|---|
| full native fixture (ALU/shifts/mult/div/loads/stores/LQ/SQ/calls/branch-likely) | mailbox bit-identical, 0 fallback dispatches |
| hybrid fixture (COP1 float block mid-program) | mailbox bit-identical; fallback block executed by the interpreter core with seamless state transfer back to native |
| **disc-boot fixture** (same program wrapped in an ISO9660 image: SYSTEM.CNF -> BOOT2 ELF -> recomp -> native execution) | mailbox bit-identical with the bare-ELF oracle; generated ARM64 blocks byte-identical |
| proper-image formats: raw 2352 Mode1 / Mode2 Form1 (+pregap), gzip ISO, NRG header, multi-extent files | all load, boot-chain and first instruction verified; raw dumps normalized to plain 2048 images on packaging |
| PS1 / UDF-only / little-endian-ELF (IRX) inputs | rejected with actionable messages; PS1 discs stay readable via `pnrecomp iso info` |
| disc retention (`recomp` -> `package` -> APK assets -> `pnrt_install_disc`) | byte-identical image through the whole chain; runtime VFS serves the boot chain on the Android side |
| **streamed retail discs** (>64 MiB: chunked SHA-256 with live progress, file-backed ISO9660 reader, disk-to-disk retention, cooperative cancel) | 1.31 GiB image loads/analyzes in bounded memory; cancel aborts mid-hash; analysis identical to the compact image |
| compat DB (SQLite, embedded amalgamation) | schema, upserts, bbots, run records, exports |
| **APK Signature Scheme v2 (built-in signer)** | RSA-2048/PKCS#1 v1.5/SHA-256 implemented in-tree: `pnrecomp package` signs with NO java and NO SDK; results cross-verified by the reference `apksigner` |
| **real homebrew smoke** (PS2Grid.elf, ps2sdk LE build, sha256-published upstream) | analyze (77% EE native), `iso build` bootable-disc wrap, disc recomp, signed APK - all through the standard pipeline |
| Windows cross build (zig `x86_64-windows-gnu`) | `pnrecomp.exe`: 2.4 MB static PE32+ console binary from the identical sources |

## Quick start

```sh
make -j$(nproc)                 # host tooling (g++ + libsqlite3-dev + zlib)
./scripts/run-e2e.sh            # provisions an aarch64 toolchain if needed,
                                # then proves native-vs-oracle equivalence

./build/pnrecomp analyze GAME.elf --json
./build/pnrecomp recomp  GAME.iso -o out/research   # disc images work too
./build/pnrecomp iso info GAME.iso                 # layout + boot chain
./build/pnrecomp iso build GAME.elf -o testrom.iso  # wrap an ELF into a ROM
./build/pnrecomp package out/research --target apk   # BUILDS + SIGNS the APK
adb install -r out/research/package-apk/app-debug.apk
```

`package --target apk` assembles the whole APK itself (prebuilt skeleton +
freshly linked libpnhybrid.so + embedded disc) and signs it with the
**built-in APKv2 signer** (RSA-2048 debug key compiled into pnrecomp) -
no Gradle, no Android SDK, no NDK, no CMake, no Kotlin and **not even
java** are needed on the build machine. Every zip entry is CRC +
alignment verified before signing; after signing the built-in verifier
recomputes the three-region content digest and validates the RSA
signature, and when a JDK happens to be installed the result is
additionally cross-checked with the bundled reference `apksigner.jar`.

The disc image is embedded in the APK (whole up to 1 GiB, split into
256 MiB sha256-manifested parts above that). The app merges the parts on
**first launch**, verifies each one, installs the image and boots - the
status overlay shows every step on screen.

Windows console binary (cross-built from the same tree; the toolchain
needed to assemble the per-game libpnhybrid.so ships next to it):

```sh
# from the source tree (zig 0.13):
zig c++ -target x86_64-windows-gnu -O2 -DSQLITE_THREADSAFE=0 \
  -Irecomp/include -Iruntime/include -Ithird_party/sqlite \
  tools/pnrecomp.cpp recomp/src/*.cpp runtime/*.c \
  third_party/sqlite/sqlite3.c -o build/pnrecomp.exe

# the shipped layout (see the pn-hybrid-1.5.0-windows bundle):
#   pnrecomp.exe          - the CLI (analyze/recomp/package/iso/db/...)
#   apps/                 - the Android template (skeleton + prebuilts)
#   toolchain/zig/zig.exe - assembles + links libpnhybrid.so per game
pnrecomp recomp GAME.iso -o project
pnrecomp package project --name MyGame
adb install -r project\package-apk\app-debug.apk
```

The `apps/win32/` sources (single-window GUI workbench) are included for
reference builds.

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
