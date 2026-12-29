<img src="tools/coslogo.bmp" alt="logo (:" width="300">

# Crusader OS
Open source operating system. Build for x86 processors. Build on Crusader-OS-v03 which was build on Crusader-OS-v02.... Made for highschool competition.
## Introduction
This operating system is build by an IT high school student. First version of this operating system started as my first C project ever so you shouldn't expect much, even thought later it did grow up to something i thought i'd never achieve in this area. Please note that I AM NOT responsible for any harm my OS does to your hardware if you are (excuse my dictionary) dumb enough to trey to boot it on hardware. I did that and yeah, it can work but I highly recommend using a virtual machine.

## How to compile and run
Use **make a** to compile, you'll need to install all tools like gcc etc.

## Mentions
<ul>
    <li>GRUB 2
    <li><a href="https://www.youtube.com/@nanobyte-dev">Nanobyte's youtube series, my starting point and Crusader OS v01 base </a>
    <li><a href="https://wiki.osdev.org/"> OSDEV wiki </a>
    <li>My friends L.M. &lt;3 with her crazy ideas and D.C. with his full support.
    <li>
    <li>
    <li>
</ul>

## Architecture
A long time ago in a galaxy far, far away...
I use GRUB 2 Multiboot 1 standart for whom loader.s provides settings and then runs kmain() in kernel.c. Since GRUB automatically puts me to CPU protected mode, I just need to create my own global descriptor table (using GRUB's default isn't reasonable)



--
arch/idt.h (struct definitions only) — read registers_t and idt_entry_t now, before the asm.
arch/interrupts.s — the actual ISR/IRQ stubs that build a registers_t on the stack and call into C. Read this before idt.c — the stubs are what idt.c points the table at.
arch/idt.c — builds the 256-entry table, remaps the PIC, dispatches. The part that ties stubs → actual handling logic (PS/2, PIT, page fault).
arch/paging.c + paging.h — called right after init_idt() in kmain, and depends on it (page fault is IRQ14, needs IDT ready first).
arch/setjmp.s + setjmp.h — independent utility, no boot-order dependency. Read last; only matters once you're in kernel/task.c territory for context switching.