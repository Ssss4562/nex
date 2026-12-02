/* Nex ARM (ARMv7-A) bring-up: entry from QEMU `virt` (r2 = device tree blob), vectors, IRQ glue */
.section .text.boot, "ax"
.arm
.global _start
_start:
    cpsid if                            @ interrupts off, SVC mode
    mov r4, r2                          @ keep the DTB pointer
    ldr sp, =stack_top
    ldr r0, =__bss_start
    ldr r1, =__bss_end
    mov r2, #0
1:  cmp r0, r1
    strlo r2, [r0], #4
    blo 1b
    ldr r0, =vectors
    mcr p15, 0, r0, c12, c0, 0          @ VBAR
    cps #0x12                           @ IRQ mode stack
    ldr sp, =irq_stack_top
    cps #0x17                           @ abort mode stack
    ldr sp, =exc_stack_top
    cps #0x1b                           @ undefined mode stack
    ldr sp, =exc_stack_top
    cps #0x13                           @ back to SVC
    mov r0, r4
    bl kmain
hang:
    wfi
    b hang

.align 5
vectors:
    ldr pc, =_start
    ldr pc, =undef_entry
    ldr pc, =svc_entry
    ldr pc, =pabt_entry
    ldr pc, =dabt_entry
    ldr pc, =_start
    ldr pc, =irq_entry
    ldr pc, =_start
.ltorg

undef_entry: mov r0, #1
             b exc_common
svc_entry:   mov r0, #2
             b exc_common
pabt_entry:  mov r0, #3
             b exc_common
dabt_entry:  mov r0, #4
exc_common:
    mov r1, lr
    mrs r2, spsr
    bl exception_c
    b hang

irq_entry:
    sub lr, lr, #4
    push {r0-r3, r12, lr}
    bl irq_c
    ldm sp!, {r0-r3, r12, pc}^          @ return and restore CPSR

.section .bss
.align 4
.skip 16384
stack_top:
.skip 4096
irq_stack_top:
.skip 4096
exc_stack_top:
