# The "Peanuts Native" bundle — fully self-contained system

## Requirement

The final ZIP contains everything required to build, run and test pn-hybrid
with **no external downloads**: Android SDK, Android NDK, Gradle wrapper,
ARM64 cross-compiler, Vulkan validation layers, asset-analysis tools (the
pnrecomp pipeline itself), static-recompilation pipeline, open-source
emulation modules, UI framework, CLI tools, documentation, compatibility
database.

## Implementation

Because the SDK/NDK are multi-gigabyte upstream binaries that must not be
modified or re-hosted, the requirement is met with a **provision + assemble**
flow that is explicit, hash-pinned and reproducible:

1. `tools/fetch-toolchain.sh` (one-time, online)
   - downloads exactly the versions in `tools/manifests/toolchain.manifest`
   - installs them under `third_party/toolchain` (user-space, no root)
   - records the SHA-256 of every archive in `third_party/toolchain/toolchain.lock`
     (trust-on-first-use; we never fabricate hashes)
   - provisions the Gradle wrapper (`gradle wrapper 8.7` writes the wrapper
     jar + scripts into `apps/android`)
   - runs `scripts/setup-aarch64-toolchain.sh` (aarch64 binutils + gcc +
     qemu via `apt-get download` + `dpkg -x`, no root) and
     `scripts/fetch-cores.sh` (Play! core, user-sourced, GPL-3.0)
2. `tools/make-peanuts-zip.sh`
   - verifies every hash in `toolchain.lock`
   - assembles `peanuts-native-bundle-1.0.0.zip`:
     * the full repository (sources, docs, schema, scripts, tests)
     * the complete `third_party/toolchain` tree (SDK + NDK + Gradle + qemu +
       cross tools + Vulkan layers)
     * the user-sourced Play! core (`third_party/play-`)
     * Gradle dependency caches (offline resolution)
     * `BUNDLE.txt` with the component hash manifest

After unzipping the bundle, the documented flow works with networking
disabled:

```sh
cd pn-hybrid
make -j$(nproc)                 # CLI + recompiler + tests
scripts/run-e2e.sh              # real aarch64 verification (qemu bundled)
tools/qt-env.sh pnui            # optional GUI (Qt from the bundle)
# APK:
./build/pnrecomp recomp YOUR.elf -o out/p
./build/pnrecomp package out/p --target apk
cd out/p/package-apk && ./gradlew assembleDebug
```

## Component inventory (all in the bundle)

| component | version | role |
|---|---|---|
| Android cmdline-tools + platform 34 + build-tools 34.0.0 | latest stable | SDK |
| Android NDK | r27 | ARM64 cross-compiler (clang/lld) + CMake + Vulkan headers |
| Gradle | 8.7 | APK build (+ generated wrapper jar) |
| aarch64 binutils + gcc | 2.44 / 14.2 | native executable output + E2E |
| qemu-user | 10.0.x | executes/verifies produced ARM64 on x86 hosts |
| Vulkan tools layers | 1.3.290.0 | renderer validation |
| Play! core | tag 0.51 | fallback modules (user-sourced, GPL-3.0) |
| pnrecomp + runtime + GUI + docs + DB | 1.0.0 | this project |
