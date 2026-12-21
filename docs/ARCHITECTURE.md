# pn-hybrid architecture

## System overview

```
                user-provided PS2 binary (ELF / ISO / BIN)
                             |
                [pnrecomp CLI / Qt GUI]
                             |
                    analysis (recomp/src/analysis.cpp)
                    linear decode -> CFG -> basic blocks -> safety
                             |
             +---------------+----------------+
             | native blocks | fallback blocks|
             +---------------+----------------+
             |                |    +-----------+----------+
             |                v    v                        |
             |      emit_arm64()      pn_fb reason codes     |
             |        (pn_blocks.s)     (cop1/cop2/mmi/trap/ |
             |                |          risk heuristics)   |
             v                v                             v
       pnrt dispatcher (runtime/pnrt.c) <--- pn_ee_state (the seam)
             |   ^                                   ^
             |   | state transfer        block dispatch table |
             |   +---------------+----------------+          |
             v                   |                            |
      native ARM64 blocks  reference interpreter  Play! adapter (user-sourced)
      (generated code)     (runtime/pn_interp.c)  (adapters/play)
                                                        |
                                                  GS/VU/IOP/SPU2 modules
                                                        |
                                              Vulkan GS surface (APK)
                                          1x-4x upscaler + MSAA antialiasing
```

## The seam: pn_ee_state

One C struct (`runtime/include/pnrt/pnrt.h`) is the single source of truth for
architectural state. The generated ARM64 code embeds the numeric offsets of
its ABI fields (statically asserted in three languages' builds); the
dispatcher, the reference interpreter, the Play! adapter and the JNI surface
all operate on the same struct. Switching native -> fallback -> native is
therefore branch-table lookup + memcpy-class state movement, not a re-entrant
VM dance:

1. dispatcher picks a block by `next_pc` (binary search over the generated
   sorted table)
2. native block: call generated ARM64 function pointer
3. fallback block: call the registered `pn_fallback_core` with the SAME
   state pointer — it advances execution until it can re-enter a known block
4. unseen dispatch target (statically undiscoverable control flow): the
   fallback core executes from that exact pc

## Decisions worth knowing

- **One decoder.** `runtime/pn_decode.c` is the only instruction decoder; the
  recompiler, the interpreter and any future core all share it. Coverage
  numbers and translations cannot drift apart.
- **Portable C below the ABI line.** The runtime (dispatcher, interpreter,
  slow-path memory helpers) is freestanding C11: it links identically into
  host tests, the qemu E2E binary, the produced native executable and the
  Android APK (NDK). No libc required on the bare-metal path.
- **Big-endian memory.** EE RAM is kept big-endian exactly like hardware;
  generated loads/stores carry inline `rev`/`rev16`; slow-path helpers
  assemble BE in C. The E2E fixtures cross-verify this against the oracle.
- **Blocks, not functions.** Translation units are basic blocks (delay-slot
  glued, <= 64 instructions), which keeps fallback granularity fine and
  makes the fallback-trigger visualizer a direct rendering of the table.
- **Dispatch by pc.** `next_pc` is the only control-flow channel between
  blocks; direct branches store a constant, `JR/JALR` store a captured
  register value. No chained jumps: blocks return to the dispatcher, which
  makes runtime re-dispatch and future SMC invalidation local to one place.

## Output artifacts

`pnrecomp recomp` produces a fully self-describing directory:

```
out/
  pn_blocks.s     generated ARM64 (blocks + dispatch table + entry + image)
  pn_image.bin    embedded initial RAM image (referenced via .incbin)
  manifest.json   per-block metadata, coverage, fallback reasons
```

`pnrecomp package` then produces either:

- `package-native/`: bare-metal ARM64 executable project (Makefile + driver
  + runtime sources; runs under qemu or on-device via adb)
- `package-apk/`: complete Android project with the blocks compiled into the
  native library, the Vulkan GS surface, touch controls, upscaler and MSAA
