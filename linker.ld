ENTRY(_start)
SECTIONS
{
    . = 1M;
    .text : ALIGN(4K) { _text_start = .; *(.multiboot) *(.text*) _etext = .; }
    .rodata : ALIGN(4K) { *(.rodata*) }
    .data : ALIGN(4K) { *(.data*) }
    .bss : ALIGN(4K) { *(COMMON) *(.bss*) }
    . = ALIGN(4K);
    _kernel_end = .;
}
