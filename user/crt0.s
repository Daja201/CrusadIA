bits 32
section .text
global _start
extern main

_start:
    xor ebp, ebp         ;null ebp
    mov eax, [esp]       ;load argc
    lea ebx, [esp+4]     ;put pointer to ebx
    and esp, -16         ;align stack
    push ebx             
    push eax
    call main            
    mov eax, 1           ;syscall 128 exit
    int 0x80
    jmp $
section .note.GNU-stack noalloc noexec nowrite progbits
