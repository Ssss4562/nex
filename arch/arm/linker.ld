ENTRY(_start)
SECTIONS {
    . = 0x40100000;
    .text : { *(.text.boot) *(.text .text.*) }
    .rodata : ALIGN(4096) { *(.rodata .rodata.*) }
    .data : ALIGN(4096) { *(.data .data.*) }
    .bss : ALIGN(4096) { __bss_start = .; *(COMMON) *(.bss .bss.*) __bss_end = .; }
    /DISCARD/ : { *(.comment) *(.note*) *(.ARM.attributes) *(.ARM.exidx*) }
}
