# Play! fallback integration

The hybrid runtime ships with a built-in fallback core: the reference
interpreter (`pnrt_interp_fallback`). It fully executes every instruction the
analyzer routes to fallback **for the interpreter-supported subset**
(COP1 single-precision, basic COP0 reads, etc.).

For production-grade fallback of the rest of the machine (COP2/VU macro mode,
MMI, privileged COP0 flows, timing behavior, and the GS/VU/IOP/SPU2 modules),
the system integrates **Play!** as an open-source core:

- upstream: https://github.com/jpd002/Play-
- license: GPL-3.0-or-later (see LICENSING.md)
- Play! is **user-sourced**: nothing from it is distributed in this repository

## Wiring the core (one-time)

```sh
scripts/fetch-cores.sh            # clones the pinned tag into third_party/play-
cmake -B build -DPN_ENABLE_PLAY=ON
cmake --build build
```

`scripts/fetch-cores.sh` clones the pinned tag, records the commit hash in
`third_party/cores.lock`, and prints the verified hash. Pinning matters: the
adapter in `play_fallback.cpp` is compiled against that exact tree.

## Adapter contract

`adapters/play/play_fallback.cpp` implements the runtime's
`pn_fallback_core` contract:

1. Enter at `s->next_pc` (dispatcher has already set `s->pc`).
2. Copy the integer register file `pn_ee_state <-> Play! CMIPS::m_State`.
3. Execute one EE basic block through Play!'s executor.
4. Store back `s->next_pc` and return 0.

RAM is **zero-copy**: both sides share the same big-endian 32 MB backing
store, so no memory copying is needed at the seam - only the integer state.

## GS/VU/IOP modules

When `PN_ENABLE_PLAY=ON` is active, the APK's native library links Play!'s
module set: GS handler (feeding the Vulkan GS surface in
`apps/android/app/src/main/cpp/`), VU0/VU1, IOP + SPU2, and the HLE kernel
layer (BIOS-free boot, the "OpenBIOS" requirement). The Java/Kotlin side
selects cores at runtime through `HybridBridge`.

## Compatibility

The adapter must respect Play!'s GPL-3.0: this repository is GPL-3.0 as a
whole (see LICENSE), which keeps the combined work distributable.
