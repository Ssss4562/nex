.section .text
.global _start
_start:
    xor %ebp, %ebp
    mov (%esp), %eax
    lea 4(%esp), %ebx
    push %ebx
    push %eax
    call main
    push %eax
    call exit
1:  jmp 1b
