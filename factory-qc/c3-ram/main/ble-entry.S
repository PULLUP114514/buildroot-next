/* UART0 is still configured by the download ROM. Do not use a stack or GP. */
.section .text.qc_ble_start,"ax",@progbits
.global qc_ble_start
qc_ble_start:
    .option push
    .option norelax
    li t1, 0x60000000
    .irp byte,10,69,80,67,66,79,79,84,32,101,110,116,114,121,10
        li t2, \byte
        sw t2, 0(t1)
    .endr
    fence iorw, iorw
    tail call_start_cpu0
    .option pop
