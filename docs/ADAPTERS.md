# Fallback adapters

The hybrid runtime dispatches through a single C ABI seam:

```c
typedef int (*pn_fallback_core)(pn_ee_state* s);
```

Contract (see runtime/include/pnrt/pnrt.h):
1. enter at `s->next_pc` (`s->pc` already set by the dispatcher)
2. advance execution by >= 1 instruction (or one block)
3. update `s->next_pc` before returning
4. return 0 on success; nonzero aborts (`exit_code` already set)

## Cores

### Built-in: reference interpreter (`pnrt_interp_fallback`)
- always available, host + target, freestanding
- executes every `Impl::Native` and `Impl::InterpOnly` instruction
  (including the COP1 single-precision subset used for the E2E fallback test)
- for anything else it sets `fallback_pending_reason` and returns, so the
  dispatcher can re-route (in production: to Play!)
- this is the oracle the E2E verifier requires native output to match

### Play! adapter (`adapters/play/`)
- production core for the full machine: COP2/VU macro mode, MMI, privileged
  COP0, timing behavior, GS/VU/IOP/SPU2 modules, BIOS-free HLE boot
- user-sourced (scripts/fetch-cores.sh pins tag 0.51, records the commit in
  third_party/cores.lock); nothing from Play! is redistributed here
- zero-copy RAM sharing with the state (both big-endian); the adapter
  copies only the integer register file at the seam
- disc access through the shared ISO9660 layer: the retained disc is
  installed into the runtime (`pnrt_install_disc`, Android JNI mmaps it)
  and read via `pnrt_disc_get()` + the `pn_disc_*` APIs — IOP modules,
  streamed assets and CDVD reads use the same code the host CLI uses
  (see docs/DISC_PIPELINE.md)
- compiled only with -DPN_HAS_PLAY (CMake option PN_ENABLE_PLAY=ON)
- see adapters/play/README.md for the exact wiring points

## Adding a new core (e.g. a DobieStation adapter)

1. implement `int my_core(pn_ee_state* s)` honoring the contract
2. register with `pnrt_set_fallback(s, my_core, "mycore")`
3. profile your core's coverage in the compat DB (`runs.kind` /
   `bbots.fallback_rate`)

### Disc installation on Android (1.4.0)

The APK pipeline embeds the retained disc image in **APK assets** so the
packaged app is self-contained:

| disc size (normalized) | assets layout | on-device install |
| --- | --- | --- |
| <= 1 GiB | `disc/game.iso` (single asset, stored uncompressed) | copied to `filesDir/disc/game.iso` on first launch |
| 1 GiB .. 4.5 GiB | `disc/parts/pNNN.bin` (256 MiB chunks + `disc.json` manifest with per-part SHA-256) | **merged on first launch**: every part is streamed into `filesDir/disc/game.iso`, verified against its manifest SHA-256, then the runtime mmaps it (`pnrt_install_disc`) and boots |
| > 4.5 GiB | `disc.json` with `embedded: false` | push `disc/game.iso` to `getExternalFilesDir()/disc/game.iso` (adb), the app picks it up on next start |

The merge runs on a background thread with live progress in the status
overlay (never an ANR, never an invisible black screen: install, boot and
error states are always on screen). Marker files key the installed image to
the exact `disc.json`, so an APK update carrying a different disc
re-installs automatically.

Tuning knobs (CLI): `pnrecomp package --part-size <bytes>` (default
256 MiB) and `--single-limit <bytes>` (default 1 GiB).
