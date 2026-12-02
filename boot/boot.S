.set MAGIC, 0x1BADB002
.set FLAGS, 7
.section .multiboot, "a"
.align 4
.long MAGIC
.long FLAGS
.long -(MAGIC + FLAGS)
.long 0, 0, 0, 0, 0
.long 0, 0, 0, 0               /* video: mode_type 0 (linear), no size preference -> use gfxpayload from grub.cfg */

.section .bss
.align 16
.global boot_stack_bottom
boot_stack_bottom:
.skip 32768
.global boot_stack_top
boot_stack_top:

.section .text
.global _start
_start:
    cli
    mov $boot_stack_top, %esp
    push $0
    popf
    push %ebx
    push %eax
    call kmain
1:  hlt
    jmp 1b
