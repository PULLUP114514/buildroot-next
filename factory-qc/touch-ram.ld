ENTRY(_start)
MEMORY { RAM (rwx) : ORIGIN = 0x20000000, LENGTH = 8K }
SECTIONS {
    .text : { KEEP(*(.init)) *(.text .text.*) *(.rodata .rodata.*) *(.touch_version) } > RAM
    .data : {
        . = ALIGN(4); _data_lma = .; _data_vma = .;
        PROVIDE(__global_pointer$ = . + 0x800);
        *(.data .data.* .sdata .sdata.* .srodata .srodata.*)
        . = ALIGN(4); _edata = .;
    } > RAM
    .bss (NOLOAD) : {
        . = ALIGN(4); _sbss = .; *(.bss .bss.* .sbss .sbss.* COMMON)
        . = ALIGN(4); _ebss = .;
    } > RAM
    _eusrstack = ORIGIN(RAM) + LENGTH(RAM);
    ASSERT(_ebss + 768 <= _eusrstack, "touch QC does not fit SRAM")
}
