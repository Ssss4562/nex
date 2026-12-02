/* Nex x86_64: multiboot (v1) entry in 32-bit protected mode -> long mode -> kmain(magic, mbi) */
#define MB_MAGIC 0x1BADB002
#define MB_FLAGS 0x00000003          /* page-align modules, memory info */
.section .multiboot, "a"
.align 4
.long MB_MAGIC, MB_FLAGS, -(MB_MAGIC+MB_FLAGS)

.section .bss
.align 4096
pml4:  .skip 4096
pdpt:  .skip 4096
pd:    .skip 4096*4                  /* 4 page directories = 4 GB identity map with 2 MB pages */
.align 16
stack_bottom: .skip 32768
stack_top:

.section .rodata
.align 8
gdt64:
    .quad 0
    .quad 0x00209A0000000000          /* 0x08: 64-bit code, DPL0 */
    .quad 0x0000920000000000          /* 0x10: data */
gdt64_end:
gdt64_ptr:
    .word gdt64_end - gdt64 - 1
    .quad gdt64
msg_nolm: .asciz "Nex x86_64: this CPU has no long mode (64-bit) - use the x86_32 kernel"

.section .text
.code32
.global _start
_start:
    cli
    mov $stack_top, %esp
    mov %eax, %edi                    /* multiboot magic */
    mov %ebx, %esi                    /* multiboot info */
    /* long mode available? */
    mov $0x80000000, %eax
    cpuid
    cmp $0x80000001, %eax
    jb 9f
    mov $0x80000001, %eax
    cpuid
    test $(1<<29), %edx
    jz 9f
    /* identity-map the first 4 GB: PML4[0] -> PDPT; PDPT[0..3] -> 4 PDs of 2 MB pages */
    mov $pdpt, %eax
    or $3, %eax
    mov %eax, pml4
    mov $0, %ecx
1:  mov %ecx, %eax
    shl $12, %eax
    add $pd, %eax
    or $3, %eax
    mov %eax, pdpt(,%ecx,8)
    inc %ecx
    cmp $4, %ecx
    jne 1b
    mov $0, %ecx
2:  mov %ecx, %eax
    shl $21, %eax
    or $0x83, %eax                    /* present | writable | 2 MB page */
    mov %eax, pd(,%ecx,8)
    inc %ecx
    cmp $2048, %ecx
    jne 2b
    mov $pml4, %eax
    mov %eax, %cr3
    mov %cr4, %eax
    or $(1<<5), %eax                  /* PAE */
    mov %eax, %cr4
    mov $0xC0000080, %ecx
    rdmsr
    or $(1<<8), %eax                  /* EFER.LME */
    wrmsr
    mov %cr0, %eax
    or $0x80000001, %eax              /* PG | PE */
    mov %eax, %cr0
    lgdt gdt64_ptr
    ljmp $0x08, $long_mode
9:  /* no long mode: tell the user on the VGA text screen */
    mov $msg_nolm, %esi
    mov $0xB8000, %edi
3:  movb (%esi), %al
    test %al, %al
    jz 4f
    mov %al, (%edi)
    movb $0x4F, 1(%edi)
    inc %esi
    add $2, %edi
    jmp 3b
4:  hlt
    jmp 4b

.code64
long_mode:
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss
    xor %ax, %ax
    mov %ax, %fs
    mov %ax, %gs
    mov $stack_top, %rsp
    xor %rbp, %rbp
    mov %edi, %edi                    /* zero-extend magic -> rdi, mbi -> rsi */
    mov %esi, %esi
    call kmain
5:  cli
    hlt
    jmp 5b
