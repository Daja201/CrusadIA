<img src="tools/coslogo.bmp" alt="logo (:" width="300">

# Crusader OS
Open source operating system. Build for x86 processors. Build on Crusader-OS-v03 which was build on Crusader-OS-v02.... Made for highschool competition.
## Introduction
This operating system is build by an IT high school student. First version of this operating system started as my first C project ever so you shouldn't expect much, even thought later it did grow up to something i thought i'd never achieve in this area. Please note that I AM NOT responsible for any harm my OS does to your hardware. I did most of the testing on qemu. Althought I also run it on my HP mini 210.

## How to compile and run
Use **make a** to compile and run, you'll need to install all required tools like gcc etc.

#### Debian based distros:
```bash
sudo apt install build-essential gcc-multilib nasm grub-common grub-pc-bin xorriso qemu-system-x86 qemu-system-gui
```

## Mentions
<ul>
    <li>GRUB 2
    <li><a href="https://www.youtube.com/@nanobyte-dev">Nanobyte's youtube series, my starting point and Crusader OS v01 base </a>
    <li><a href="https://wiki.osdev.org/"> OSDEV wiki </a>
    <li>My friends L.M. &lt;3 with her crazy ideas and D.C. with his full support.
    <li><a href="https://www.youtube.com/@aptrock327">Further knowledge support</a>
    <li><a href="https://www.youtube.com/@Computerphile">Info about cryptography</a>
    <li>
</ul>

## Architecture
A long time ago in a galaxy far, far away... I will try to simplify the whole boot and run process here, it may not really be updated tho so please use your own thinking when building on top of this project.<br>
I use GRUB 2 Multiboot 1 standart for whom [loader.s] provides settings and then runs kmain() in [kernel.c]. Since GRUB automatically puts me to CPU protected mode, I just needed to create my own global descriptor table (using GRUB's default isn't reasonable) [gdt.c]. I handle system interrupts in [interrupts.s] and [idt.c]. Timer driven interrupt 32 also switches multitasking. For my memory management, I've written 2 level [paging.c] (page tables and directories, up to standart 4gb mem). [pmm.c] takes up the physical memory allocation in 4KiB blocks. 

SOC ADD COMPARISION OF SPEED ME VS 1ST LINUX KERNEL