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
