bits 32

extern fault_handler
extern schedule_handler
extern syscall_dispatch

%macro ISR_NOERRCODE 1                      
  global isr%1
  isr%1:
    cli                                         ;disable interrupts
    push byte 0                                 ;pushes dummy error code
    push byte %1                                ;pushes interrupt number
    jmp isr_common_stub                          
%endmacro

%macro ISR_ERRCODE 1
  global isr%1
  isr%1:
    cli
    push byte %1                                ;same but no dummy, ISR_ERRCODE interrupts provide error number before
    jmp isr_common_stub
%endmacro

ISR_NOERRCODE 0    ;cpu exceptions
ISR_NOERRCODE 1
ISR_NOERRCODE 2
ISR_NOERRCODE 3
ISR_NOERRCODE 4
ISR_NOERRCODE 5
ISR_NOERRCODE 6
ISR_NOERRCODE 7
ISR_ERRCODE   8
ISR_NOERRCODE 9
ISR_ERRCODE   10
ISR_ERRCODE   11
ISR_ERRCODE   12
ISR_ERRCODE   13
ISR_ERRCODE   14
ISR_NOERRCODE 15
ISR_NOERRCODE 16
ISR_ERRCODE   17
ISR_NOERRCODE 18
ISR_NOERRCODE 19
ISR_NOERRCODE 20
ISR_NOERRCODE 21
ISR_NOERRCODE 22
ISR_NOERRCODE 23
ISR_NOERRCODE 24
ISR_NOERRCODE 25
ISR_NOERRCODE 26
ISR_NOERRCODE 27
ISR_NOERRCODE 28
ISR_NOERRCODE 29
ISR_ERRCODE   30
ISR_NOERRCODE 31
;
;ISR_NOERRCODE 32   ;dedicated below, timer
ISR_NOERRCODE 33    ;other PIC
ISR_NOERRCODE 34
ISR_NOERRCODE 35
ISR_NOERRCODE 36
ISR_NOERRCODE 37
ISR_NOERRCODE 38
ISR_NOERRCODE 39
ISR_NOERRCODE 40
ISR_NOERRCODE 41
ISR_NOERRCODE 42
ISR_NOERRCODE 43
ISR_NOERRCODE 44
ISR_NOERRCODE 45
ISR_NOERRCODE 46
ISR_NOERRCODE 47

isr_common_stub:    
    pusha             ;save cpu state
    push ds
    push es
    push fs
    push gs
    mov ax, 0x18      ;load GDT_KERNEL_DATA_SEL from gdt.h
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    push esp          ;pass pointer to fault_handler() in idt.c
    call fault_handler
    add esp, 4
    pop gs            ;clean, take back from stack and follow on
    pop fs
    pop es
    pop ds
    popa
    add esp, 8
    iret             ;return but from interrupt

global isr32                
isr32:               ;multitasking, new task every interrupt 32
    cli
    push byte 0 
    push byte 32 
    pusha     
    push ds 
    push es
    push fs
    push gs
    mov ax, 0x18    
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    push esp     
    call schedule_handler
    mov esp, eax  
    mov al, 0x20 
    out 0x20, al  
    pop gs  
    pop fs
    pop es
    pop ds
    popa       
    add esp, 8       
    iret

global isr128
isr128:            ;basically linuxes 0x80, interrupt for ring3 programs to call ring0 func
    cli
    push byte 0
    push byte 128
    pusha
    push ds
    push es
    push fs
    push gs
    mov ax, 0x18
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    push esp
    call syscall_dispatch
    add esp, 4
    mov [esp+44], eax
    pop gs
    pop fs
    pop es
    pop ds
    popa
    add esp, 8
    iret

section .note.GNU-stack
    align 4
    db 0