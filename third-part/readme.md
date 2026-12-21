# third_party

This directory holds user-provisioned components. It is intentionally empty
in the repository:

- `toolchain/` + `toolchain-dl/`: filled by `tools/fetch-toolchain.sh` and
  `scripts/setup-aarch64-toolchain.sh` (SDK, NDK, Gradle, qemu, aarch64
  cross tools; SHA-256 pinned in `toolchain.lock`)
- `play-/`: the Play! fallback core, cloned by `scripts/fetch-cores.sh`
  (user-sourced; never redistributed by this repository)

Nothing in here is part of the repository's own distribution.
