# Build guide

## Host tooling (CLI, recompiler, tests)

Dependency-free path (CI path):

```sh
make -j$(nproc)          # needs: g++ (>=11), gcc, make, libsqlite3-dev,
                         #        zlib (libz-dev / zlib1g) for gzip disc
                         #        image support
make test                # host unit tests
./scripts/run-e2e.sh     # + real ARM64 verification (see below)
```

`zlib` ships everywhere by default (both the C library and the Android NDK
link it without extra flags; the CLI links `-lz` on the host).

CMake path (optional, for IDE integration):

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build
```

## E2E verification (real aarch64 execution)

`scripts/run-e2e.sh`:

1. finds `aarch64-linux-gnu-as/ld/gcc` and `qemu-aarch64` on PATH, or
2. uses `PN_A64_*`/`PN_QEMU` overrides, or
3. provisions a user-space toolchain via
   `scripts/setup-aarch64-toolchain.sh` (`apt-get download` +
   `dpkg -x` into `third_party/toolchain`, no root)

Then it recompiles the synthetic fixtures, assembles + links them bare-metal
(freestanding C runtime + `driver_template.s`, no libc), runs them under
qemu, and requires bit-identical mailbox results with the interpreter
oracle.

## Android APK

Prerequisite: `tools/fetch-toolchain.sh` (SDK 34, NDK r27, Gradle 8.7 into
`third_party/toolchain`) or an existing SDK/NDV install.

```sh
./build/pnrecomp recomp GAME.elf -o out/research
./build/pnrecomp package out/research --target apk
cd out/research/package-apk
export ANDROID_HOME=<sdk path>    # or third_party/toolchain/android
./gradlew assembleDebug
adb install app/build/outputs/apk/debug/app-debug.apk
```

The APK's native library contains the recompiled blocks (`pn_blocks.s`
compiled by the NDK, initial RAM image via `.incbin`), the hybrid dispatcher,
the reference fallback interpreter, the Play! adapter (if
`-DPN_ENABLE_PLAY=ON` and `scripts/fetch-cores.sh` was run), and the Vulkan
GS surface.

## Qt6 GUI

```sh
sudo apt install qt6-base-dev libqt6sql6-sqlite   # or use the Qt online installer
cmake -B build-qt -DPN_ENABLE_QT=ON
cmake --build build-qt -j
./build-qt/apps/qt/pnui
```

## Native ARM64 executable (no Android)

```sh
./build/pnrecomp recomp GAME.elf -o out/research
./build/pnrecomp package out/research --target native
cd out/research/package-native
make run          # qemu-aarch64; or: make on-device
```

## Full offline bundle (Peanuts Native)

```sh
tools/fetch-toolchain.sh     # one-time, online
tools/make-peanuts-zip.sh    # -> peanuts-native-bundle-1.0.0.zip
```
