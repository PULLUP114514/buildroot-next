.section .text.entry,"ax"
.globl _start
_start:
    mv t0, sp
    li sp, 0x3d000
    addi sp, sp, -32
    sd t0, 0(sp)
    sd ra, 8(sp)
    csrrci t1, mstatus, 8
    sd t1, 16(sp)
    call uart_call
    ld t1, 16(sp)
    ld ra, 8(sp)
    ld sp, 0(sp)
    fence iorw, iorw
    csrw mstatus, t1
    ret
