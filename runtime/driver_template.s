# SPDX-License-Identifier: GPL-3.0-or-later
# pn-hybrid bare-metal ARM64 driver template (native executable output).
#
# Links against: pn_blocks.s (generated), pnrt.c, pn_interp.c, pn_decode.c
# Freestanding: no libc, no dynamic loader. Runs on ARM64 Linux (incl. qemu
# user-mode, Termux, Android adb shell).
#
# Output protocol: prints the final mailbox value as 8 hex chars + newline,
# exits 0 on a clean halt mailbox. See tests/verify-native.sh.
    .arch armv8-a
    .balign 4
    .global _start
_start:
    /* pnrt_init(&pn_state, pn_ram, pn_scratch) */
    ldr x0, =pn_state
    ldr x1, =pn_ram
    ldr x2, =pn_scratch
    bl pnrt_init

    /* load the embedded initial RAM image */
    ldr x0, =pn_state
    bl pnrt_load_image

    /* built-in fallback core: the reference interpreter */
    ldr x0, =pn_state
    ldr x1, =pnrt_interp_fallback
    ldr x2, =0
    bl pnrt_set_fallback

    /* entry pc from the generated pn_entry */
    ldr x9, =pn_entry
    ldr w1, [x9]
    ldr x0, =pn_state
    bl pnrt_set_entry

    /* run */
    ldr x0, =pn_state
    mov x1, #0x40000000          /* cycle budget: 2^30 */
    bl pnrt_run
    mov w19, w0                 /* exit code */

    /* mailbox -> 8 hex chars + '\n' on stdout (syscall write) */
    ldr x0, =pn_state
    bl pnrt_get_mailbox
    mov w18, w0
    ldr x1, =pn_hbuf
    mov x2, #0                  /* index */
    mov x3, #28                 /* shift */
1:
    lsr w4, w18, w3
    and w4, w4, #15
    cmp w4, #9
    b.ls 2f
    add w4, w4, #55             /* 'A' - 10 */
    b 3f
2:
    add w4, w4, #48             /* '0' */
3:
    strb w4, [x1, x2]
    add x2, x2, #1
    subs x3, x3, #4
    b.ge 1b
    mov w4, #10
    strb w4, [x1, x2]

    mov x0, #1                  /* fd = stdout */
    ldr x1, =pn_hbuf
    mov x2, #9
    mov w8, #64                 /* write */
    svc #0

    /* second line: native_blocks (8 hex) + fallback_blocks (8 hex) */
    ldr x0, =pn_state
    bl pnrt_get_native_blocks
    ldr x1, =pn_hbuf
    mov x2, #0
    mov x3, #28
4:
    lsr w4, w0, w3
    and w4, w4, #15
    cmp w4, #9
    b.ls 5f
    add w4, w4, #55
    b 6f
5:
    add w4, w4, #48
6:
    strb w4, [x1, x2]
    add x2, x2, #1
    subs x3, x3, #4
    b.ge 4b
    mov w4, #10
    strb w4, [x1, x2]

    mov x0, #1
    ldr x1, =pn_hbuf
    mov x2, #9
    mov w8, #64
    svc #0

    ldr x0, =pn_state
    bl pnrt_get_fallback_blocks
    ldr x1, =pn_hbuf
    mov x2, #0
    mov x3, #28
7:
    lsr w4, w0, w3
    and w4, w4, #15
    cmp w4, #9
    b.ls 8f
    add w4, w4, #55
    b 9f
8:
    add w4, w4, #48
9:
    strb w4, [x1, x2]
    add x2, x2, #1
    subs x3, x3, #4
    b.ge 7b
    mov w4, #10
    strb w4, [x1, x2]

    mov x0, #1
    ldr x1, =pn_hbuf
    mov x2, #9
    mov w8, #64
    svc #0

    mov w0, #0
    mov w8, #93                 /* exit */
    svc #0

    .bss
    .balign 16
    .global pn_ram
pn_ram:
    .space 33554432             /* 32 MB EE RAM (16-byte aligned) */
    .balign 16
    .global pn_scratch
pn_scratch:
    .space 16384                /* 16 KB scratchpad */
    .balign 16
    .global pn_state
pn_state:
    .space 768                  /* pn_ee_state + slack */
    .balign 8
pn_hbuf:
    .space 16
