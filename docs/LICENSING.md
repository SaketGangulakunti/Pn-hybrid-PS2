# Licensing

## This project

pn-hybrid is GPL-3.0-or-later (`LICENSE`). GPL is deliberate: the fallback
path integrates GPL cores (Play!), and GPL-3.0 keeps the combined work
cleanly distributable.

## Components the user sources

| component | license | how it arrives |
|---|---|---|
| Play! (https://github.com/jpd002/Play-) | GPL-3.0-or-later | `scripts/fetch-cores.sh` clones pinned tag 0.51; **never redistributed in this repo** |
| GCC / binutils | GPL-3.0 | `scripts/setup-aarch64-toolchain.sh` (Debian packages) |
| qemu | GPL-2.0 | same |
| Gradle | Apache-2.0 | `tools/fetch-toolchain.sh` |
| Android SDK / NDK | Android SDK Terms of Service / NDK component licenses | `tools/fetch-toolchain.sh`; upstream binaries unmodified |
| Qt6 | GPL-3.0 (LGPL-3.0 components) | system package / upstream installer (optional, GUI only) |
| Vulkan Validation Layers | Apache-2.0 | `tools/fetch-toolchain.sh` |

## Compatibility rules

- The `pn_fallback_core` interface is a clean C ABI seam; linking Play!
  (GPL) into the same binary as this project (GPL) is fine. Proprietary
  re-hosting is NOT permitted for the combined work.
- The recompiler core, runtime, CLI, tests and fixtures carry no GPL-3.0
  incompatible obligations on their own beyond the project license.
- The generated output of the pipeline (pn_blocks.s etc.) is a translation
  of the *user's* binary; the user is responsible for their rights over
  their input. This project's license covers the tooling, not the user's
  data.
