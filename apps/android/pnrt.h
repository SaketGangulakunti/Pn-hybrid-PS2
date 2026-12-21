/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pn-hybrid hybrid runtime ABI (portable C).
 *
 * Used by: the emitted ARM64 code (offsets below are the generated-code ABI),
 * pnrt.c (dispatcher + unified memory), pn_interp.c (reference interpreter /
 * built-in fallback core), the recompiler (host), the Play! fallback adapter,
 * and the JNI surface of the Android app.
 *
 * ABI: PNRT_STATE_ABI 2 (v1.3 "retail coverage" layout):
 *   - GPRs are 128-bit (EE hardware width): gpr[r][0] = low 64 bits,
 *     gpr[r][1] = high 64 bits. Integer ISA operates on [0]; LQ/SQ transfer
 *     the full 128 bits into one register; MMI media ops use both halves.
 *   - HI/LO are 128-bit: index 0 = integer accumulator half,
 *     index 1 = the EE "1" accumulator half (MULT1/MADD1/MFHI1/...).
 *   - fcr31: EE FPU control/status (bit 23 = C flag, bits 0-1 = RM).
 *   - little_endian: 1 = little-endian EE executable (ps2sdk homebrew).
 *     Written by the prologue of every generated block; read by the unified
 *     memory slow path.
 *   - fpu_acc: EE FPU ACC register (ADDA/MULA/MADD/MADDA family).
 *
 * Do not reorder fields above the "host-side pointers" boundary without
 * bumping the version and regenerating all outputs.
 */
#ifndef PNRT_H
#define PNRT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
#define PN_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
extern "C" {
#else
#define PN_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif

#define PNRT_STATE_ABI 2

#define PNRT_RAM_SIZE      (32u * 1024 * 1024)
#define PNRT_SCRATCH_SIZE  (16u * 1024)
#define PNRT_RAM_MASK      0x01FFFFFFu

/* test/oracle conventions (bare-metal driver and unit tests) */
#define PNRT_VA_MAILBOX 0x70000000u
#define PNRT_VA_HALT    0x70000004u

/* exit codes */
#define PNRT_EXIT_OK           0x00000000u
#define PNRT_EXIT_MAXCYCLES    0x00EE0001u
#define PNRT_EXIT_BADMEM       0x00EE0002u
#define PNRT_EXIT_SYSCALL      0x00EE0003u
#define PNRT_EXIT_FALLBACK_ERR 0x00EE0004u
#define PNRT_EXIT_NO_DISPATCH  0x00EE0005u
#define PNRT_EXIT_USER         0x00EE0100u  /* + halt mailbox value */

typedef struct pn_ee_state pn_ee_state;

/* Fallback core contract:
 *   - enters at s->next_pc (s->pc already set by the dispatcher)
 *   - advances execution by at least one instruction (or one block)
 *   - updates s->next_pc before returning
 *   - returns 0 on success, nonzero to abort (exit_code already set)
 */
typedef int (*pn_fallback_core)(pn_ee_state* s);

typedef struct pn_ee_state {
  /* ---- generated-code ABI (emitted offsets embedded in ARM64) ---- */
  uint64_t gpr[32][2];       /* +0: [r] = lo64 (MIPS integer view),
                              *     [r]+1 = hi64 (MMI upper lanes). lo at r*16 */
  uint64_t hi[2];            /* +512, +520: HI accumulator (0=int, 1="1") */
  uint64_t lo[2];            /* +528, +536: LO accumulator */
  uint64_t cycles;          /* +544 */
  uint32_t pc;              /* +552 */
  uint32_t next_pc;         /* +556 */
  uint32_t exit_code;       /* +560 */
  uint32_t native_blocks;   /* +564 */
  uint32_t fallback_blocks; /* +568 */
  uint32_t fcr31;          /* +572: C flag = bit 23, RM = bits 0-1 */
  uint32_t little_endian;  /* +576: 1 = LE EE executable (ps2sdk) */
  uint32_t fpu_acc;        /* +580: FPU ACC (ADDA/MULA/MADD/MADDA) */
  uint64_t fpr[32];        /* +584, low 32 bits = single precision */
  /* ---------------------------------------------------------------- */
  uint32_t cop0[32];
  uint32_t sa;               /* EE SA register (MFSA/MTSA/MTSAB/MTSAH/QFSRV) */
  uint32_t mailbox;
  uint32_t last_halt;
  uint32_t fallback_pending_reason;
  /* host-side pointers: ram MUST be 16-byte aligned (LQ/SQ contract) */
  uint8_t* ram;
  uint8_t* scratch;
  void* io_user;
  /* never touched by generated code (below the ABI line): */
  pn_fallback_core fallback_core;
  const char* fallback_name;
} pn_ee_state;

/* GPR accessor offsets used by generated code and host code alike. */
#define PNRT_GPR_LO(r)  ((uint32_t)(r) * 16u)
#define PNRT_GPR_HI(r)  ((uint32_t)(r) * 16u + 8u)

PN_STATIC_ASSERT(offsetof(pn_ee_state, gpr) == 0, "abi");
PN_STATIC_ASSERT(offsetof(pn_ee_state, hi) == 512, "abi");
PN_STATIC_ASSERT(offsetof(pn_ee_state, lo) == 528, "abi");
PN_STATIC_ASSERT(offsetof(pn_ee_state, cycles) == 544, "abi");
PN_STATIC_ASSERT(offsetof(pn_ee_state, pc) == 552, "abi");
PN_STATIC_ASSERT(offsetof(pn_ee_state, next_pc) == 556, "abi");
PN_STATIC_ASSERT(offsetof(pn_ee_state, exit_code) == 560, "abi");
PN_STATIC_ASSERT(offsetof(pn_ee_state, native_blocks) == 564, "abi");
PN_STATIC_ASSERT(offsetof(pn_ee_state, fallback_blocks) == 568, "abi");
PN_STATIC_ASSERT(offsetof(pn_ee_state, fcr31) == 572, "abi");
PN_STATIC_ASSERT(offsetof(pn_ee_state, little_endian) == 576, "abi");
PN_STATIC_ASSERT(offsetof(pn_ee_state, fpu_acc) == 580, "abi");
PN_STATIC_ASSERT(offsetof(pn_ee_state, fpr) == 584, "abi");
PN_STATIC_ASSERT(offsetof(pn_ee_state, fallback_core) > 840, "below ABI line");

typedef void (*pn_block_fn)(pn_ee_state* s);

/* One entry of the generated dispatch table (see pn_blocks .s output). */
typedef struct pn_block_entry {
  uint64_t pc;    /* block start VA */
  uint64_t fn;    /* pn_block_fn, or 0 = fallback block */
  uint64_t flags; /* bit0: 1 = fallback; bits 8..15: pn_fb reason */
} pn_block_entry;

/* Provided by the generated pn_blocks.s of a recompiled project. */
extern const pn_block_entry pn_block_table[];
extern const uint64_t pn_block_count;

/* ---- runtime API ------------------------------------------------------ */
void pnrt_init(pn_ee_state* s, uint8_t* ram16, uint8_t* scratch);
void pnrt_set_fallback(pn_ee_state* s, pn_fallback_core core, const char* name);
void pnrt_set_endian(pn_ee_state* s, uint32_t little);  /* host drivers */
int pnrt_run(pn_ee_state* s, uint64_t max_cycles); /* returns exit_code */

/* Unified-memory region resolution (shared by interpreter + emitted slow
 * path). Returns a host pointer into the backing store, or 0; sets *ok. */
uint8_t* pnrt_region_ptr(pn_ee_state* s, uint32_t va, uint32_t* ok);

/* Unified-memory slow path (emitted code calls these for non-RAM regions).
 * Values are byte-assembled per the state's endianness (EE data semantics:
 * retail BE, ps2sdk homebrew LE). */
uint64_t pnrt_mem_slow_read(pn_ee_state* s, uint32_t va, uint32_t size);
void pnrt_mem_slow_write(pn_ee_state* s, uint32_t va, uint32_t size, uint64_t val);

/* Built-in reference interpreter fallback core (one block per call). */
int pnrt_interp_fallback(pn_ee_state* s);

/* Full interpreter run (oracle / CLI "run-fallback" / bbots boot testing).
 * stop_at_branch=1 -> execute exactly one basic block (fallback-core mode). */
int pn_interp_run(pn_ee_state* s, uint64_t max_instrs, int stop_at_branch);

/* Driver helpers (bare-metal native executable + JNI launcher). */

/* Copy the embedded initial RAM image (generated pn_blocks.s + pn_image.bin)
 * into the state's RAM buffer. Provided by generated code; weak-stubbed on
 * hosts. */
extern const uint8_t pn_image[];
extern const uint64_t pn_image_size;
extern const uint64_t pn_image_va;
void pnrt_load_image(pn_ee_state* s);
void pnrt_set_entry(pn_ee_state* s, uint32_t pc);
uint32_t pnrt_get_mailbox(const pn_ee_state* s);
uint32_t pnrt_get_exit(const pn_ee_state* s);
uint32_t pnrt_get_native_blocks(const pn_ee_state* s);
uint32_t pnrt_get_fallback_blocks(const pn_ee_state* s);
extern const uint64_t pn_entry;  /* emitted by the recompiler */

#ifdef __cplusplus
}  /* extern "C" */
#endif

#endif /* PNRT_H */
