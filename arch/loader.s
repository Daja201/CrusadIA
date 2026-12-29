bits 32                                                 ;32bit mode
global loader                                           ;visibility for linker
extern kmain                                            ;there is somewhere kmain function (kernel.c)
                                                            
section .multiboot                                      ;SETS DATA FOR GRUB CONF
    align 4
    dd 0x1BADB002                                       ;req by GRUB 2 Multiboot 1
    dd (1<<0) | (1<<1) | (1<<2)                         ;requests page alignment, basic mem info an vid mode > ..111
    dd -(0x1BADB002 + ((1<<0) | (1<<1) | (1<<2)))       ;makes sum of those 3 == 0, GRUB req
    dd 0
    dd 0
    dd 0
    dd 0
    dd 0 
    dd 0    
    dd 1920
    dd 1080
    dd 32

section .bss                                            ;RESERVES MEMORY FOR KERNELS STACK
    align 16

kernel_stack:
    resb 65536                                          ;reserves 64KiB stack for kernel exec

section .text
    align 4

loader:                                                     
    lea esp, [kernel_stack + 65536]                     ;switches to stack
    mov ebp, esp
    push ebx                                            ;address of mb_info
    push eax                                            ;0x2BADB002
    call kmain                                          ;passes to kmain() in kernel.c
    add esp, 8                                          ;cleans up esp

.hang:                                                      ;kills cpu if kmain comes back reference :D
    cli                                                 ;disables interrupts
    hlt                                                 ;pauses processor
    jmp .hang                                           ;repeats poor boy

section .note.GNU-stack                                 ;marks for linker that it doesnt need exec stack