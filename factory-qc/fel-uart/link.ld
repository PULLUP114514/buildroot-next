OUTPUT_ARCH(riscv)
ENTRY(_start)
MEMORY { code (rx) : ORIGIN = 0x30000, LENGTH = 4K }
SECTIONS {
    .text : { KEEP(*(.text.entry)) *(.text .text.*) *(.rodata .rodata.*) } > code
    .unsupported : { *(.data .data.* .sdata .sdata.* .bss .bss.* .sbss .sbss.* COMMON) } > code
    ASSERT(SIZEOF(.unsupported) == 0, "FEL UART state must live in its explicit SRAM mailbox")
    /DISCARD/ : { *(.comment) *(.eh_frame*) }
}
