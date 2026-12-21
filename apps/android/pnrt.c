/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Hybrid dispatcher + unified memory slow path. Portable freestanding C:
 * links into the Android APK (CMake/NDK), the produced native ARM64
 * executable, and host tests. No libc. */
#include "pnrt/pnrt.h"

/* -------- block table lookup (binary search over pc) ---------------------- */
static const pn_block_entry* pnrt_lookup(uint32_t pc) {
  uint64_t lo = 0, hi = pn_block_count;
  while (lo < hi) {
    uint64_t mid = lo + ((hi - lo) >> 1);
    uint32_t mpc = (uint32_t)pn_block_table[mid].pc;
    if (mpc == pc) return &pn_block_table[mid];
    if (mpc < pc) lo = mid + 1;
    else hi = mid;
  }
  return 0;
}

/* -------- unified memory -------------------------------------------------
 * Fast path (inlined in emitted ARM64): KSEG0 mirrors and low KUSEG map
 * directly to the 32 MB RAM image. Everything else lands here.
 *
 * Region map (v1):
 *   0x00000000..0x01FFFFFF  RAM (KUSEG)
 *   0x20000000..0x21FFFFFF  RAM (KSEG0 mirror)
 *   0x11000000..0x1100FFFF  scratchpad
 *   0x1FC00000..0x1FFFFFFF  BIOS ROM window: no BIOS is shipped; v1 reads 0.
 *                            Production routes this window and all I/O/DMA
 *                            ranges through the Play! IOP/GS adapter via
 *                            io_user handlers.
 *   PNRT_VA_MAILBOX/HALT     test-oracle mailbox
 *   everything else          reads 0 / writes dropped (documented v1 limit)
 */
uint8_t* pnrt_region_ptr(pn_ee_state* s, uint32_t va, uint32_t* ok) {
  *ok = 1;
  switch (va >> 29) {
    case 0:  /* KUSEG */
      if (va < 0x02000000u) return s->ram + va;
      if (va >= 0x11000000u && va < 0x11010000u)
        return s->scratch + (va - 0x11000000u);
      break;
    case 1:  /* KSEG0: 512MB mirror of low physical memory */
      if ((va & 0x1FFFFFFFu) < PNRT_RAM_SIZE)
        return s->ram + (va & 0x1FFFFFFFu);
      break;
    default:
      break;
  }
  *ok = 0;
  return 0;
}

uint64_t pnrt_mem_slow_read(pn_ee_state* s, uint32_t va, uint32_t size) {
  if (va == PNRT_VA_MAILBOX) return s->mailbox;
  if (va == PNRT_VA_HALT) return s->last_halt;
  uint32_t ok;
  uint8_t* p = pnrt_region_ptr(s, va, &ok);
  if (!ok || !p) return 0;
  uint64_t v = 0;
  if (s->little_endian) {
    /* ps2sdk homebrew: little-endian data */
    for (uint32_t i = 0; i < size && i < 8; i++)
      v |= (uint64_t)p[i] << (8 * i);
  } else {
    /* retail EE: big-endian data */
    for (uint32_t i = 0; i < size && i < 8; i++)
      v = (v << 8) | (uint64_t)p[i];
  }
  return v;
}

void pnrt_mem_slow_write(pn_ee_state* s, uint32_t va, uint32_t size,
                         uint64_t val) {
  if (va == PNRT_VA_MAILBOX) { s->mailbox = (uint32_t)val; return; }
  if (va == PNRT_VA_HALT) {
    s->last_halt = (uint32_t)val;
    s->exit_code = PNRT_EXIT_USER + ((uint32_t)val & 0xFFu);
    return;
  }
  uint32_t ok;
  uint8_t* p = pnrt_region_ptr(s, va, &ok);
  if (!ok || !p) return;  /* dropped write in v1 (documented limitation) */
  if (s->little_endian) {
    for (uint32_t i = 0; i < size && i < 8; i++)
      p[i] = (uint8_t)(val >> (8 * i));
  } else {
    for (uint32_t i = 0; i < size && i < 8; i++)
      p[i] = (uint8_t)(val >> (8 * (size - 1 - i)));
  }
}

/* -------- state / dispatch ---------------------------------------------- */
void pnrt_init(pn_ee_state* s, uint8_t* ram16, uint8_t* scratch) {
  uint32_t i;
  for (i = 0; i < 32; i++) {
    s->gpr[i][0] = 0; s->gpr[i][1] = 0;
    s->fpr[i] = 0; s->cop0[i] = 0;
  }
  s->hi[0] = 0; s->hi[1] = 0;
  s->lo[0] = 0; s->lo[1] = 0;
  s->cycles = 0;
  s->pc = 0; s->next_pc = 0;
  s->exit_code = 0;
  s->native_blocks = 0; s->fallback_blocks = 0;
  s->fcr31 = 0;
  s->little_endian = 0;
  s->fpu_acc = 0;
  s->sa = 0;
  s->mailbox = 0; s->last_halt = 0;
  s->fallback_pending_reason = 0;
  s->ram = ram16;
  s->scratch = scratch;
  s->io_user = 0;
  s->fallback_core = 0;
  s->fallback_name = 0;
}

void pnrt_set_endian(pn_ee_state* s, uint32_t little) {
  s->little_endian = little ? 1u : 0u;
}

void pnrt_set_fallback(pn_ee_state* s, pn_fallback_core core,
                       const char* name) {
  s->fallback_core = core;
  s->fallback_name = name;
}

int pnrt_run(pn_ee_state* s, uint64_t max_cycles) {
  while (s->exit_code == 0) {
    if (s->cycles >= max_cycles) {
      s->exit_code = PNRT_EXIT_MAXCYCLES;
      break;
    }
    const pn_block_entry* e = pnrt_lookup(s->next_pc);
    if (!e) {
      /* Unseen dispatch target: statically undiscoverable control flow.
       * Hand the exact pc to the fallback core; it advances until it can
       * re-enter a known block (the "dynamic switching" seam). */
      if (!s->fallback_core) {
        s->exit_code = PNRT_EXIT_NO_DISPATCH;
        break;
      }
      s->pc = s->next_pc;
      s->fallback_blocks++;
      if (s->fallback_core(s) != 0) {
        s->exit_code = PNRT_EXIT_FALLBACK_ERR;
        break;
      }
      continue;
    }
    s->pc = s->next_pc;
    if (e->fn != 0) {
      ((pn_block_fn)(uintptr_t)e->fn)(s);
      s->native_blocks++;
    } else {
      if (!s->fallback_core) {
        s->exit_code = PNRT_EXIT_FALLBACK_ERR;
        break;
      }
      s->fallback_blocks++;
      if (s->fallback_core(s) != 0) {
        s->exit_code = PNRT_EXIT_FALLBACK_ERR;
        break;
      }
    }
  }
  return (int)s->exit_code;
}

/* -------- initial image loader ------------------------------------------- */
extern const uint8_t pn_image[];
extern const uint64_t pn_image_size;
extern const uint64_t pn_image_va;

void pnrt_load_image(pn_ee_state* s) {
  uint64_t i;
  uint8_t* dst = s->ram + (uint32_t)pn_image_va;  /* va already masked */
  for (i = 0; i < pn_image_size; i++) dst[i] = pn_image[i];
}

/* -------- driver helpers (also used by the JNI launcher) ----------------- */
void pnrt_set_entry(pn_ee_state* s, uint32_t pc) { s->next_pc = pc; }
uint32_t pnrt_get_mailbox(const pn_ee_state* s) { return s->mailbox; }
uint32_t pnrt_get_exit(const pn_ee_state* s) { return s->exit_code; }
uint32_t pnrt_get_native_blocks(const pn_ee_state* s) { return s->native_blocks; }
uint32_t pnrt_get_fallback_blocks(const pn_ee_state* s) { return s->fallback_blocks; }
