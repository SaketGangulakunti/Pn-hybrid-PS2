# SPDX-License-Identifier: GPL-3.0-or-later
# Placeholder generated blocks (empty table).
# `pnrecomp package --target apk` replaces this file and pn_image.bin with
# the real recompiled output for the user's project. The placeholder exists
# so the template APK builds standalone (renderer + UI demo, no EE program).
.arch armv8-a

.section pnblocks, "a"
.balign 8
.global pn_block_table
.type pn_block_table, %object
pn_block_table:
    .quad 0xffffffffffffffff, 0, 0
.size pn_block_table, 24

.global pn_block_count
pn_block_count:
    .quad 0

.global pn_entry
pn_entry:
    .quad 0x0

.section pnimage, "a"
.balign 8
.global pn_image_va
pn_image_va:
    .quad 0
.global pn_image_size
pn_image_size:
    .quad 0
.global pn_image
pn_image:
.size pn_image, 0
