/* SPDX-License-Identifier: GPL-2.0-or-later */
.section .text.entry, "ax"
.global _start
_start:
    .option push
    .option norvc
    j 1f
    .ascii "EPNER001"
    .option pop
1:
    /* BootROM resumes its USB loop after each batch. */
    mv t0, sp
    li sp, 0x3e000
    addi sp, sp, -32
    sd t0, 0(sp)
    sd ra, 8(sp)
    csrrci t0, mstatus, 8
    sd t0, 16(sp)
    call erase_batch
    fence iorw, iorw
    ld ra, 8(sp)
    ld t0, 16(sp)
    ld sp, 0(sp)
    csrw mstatus, t0
    ret
