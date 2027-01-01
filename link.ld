ENTRY(loader)
KERNEL_BASE = 0xC0000000;
SECTIONS {
    . = 0xC0100000;
    .multiboot ALIGN (4) : AT(ADDR(.multiboot) - KERNEL_BASE)
    {
        *(.multiboot)
    }

    .text ALIGN (0x1000) : AT(ADDR(.text) - KERNEL_BASE)
    {
        *(.text)
    }
    .rodata ALIGN (0x1000) : AT(ADDR(.rodata) - KERNEL_BASE)
    {
        *(.rodata*)
    }
    .data ALIGN (0x1000) : AT(ADDR(.data) - KERNEL_BASE)
    {
        *(.data)
    }
    .bss ALIGN (0x1000) : AT(ADDR(.bss) - KERNEL_BASE)
    {
        *(COMMON)
        *(.bss)
    }

    . = ALIGN(0x1000);
    kernel_end = .;
}
