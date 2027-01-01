#include "klog.h"
#include "terminal.h"
#include "fs.h"
#include "vfs.h"
#include "rtc.h"
#include "string.h"
#include "vesa.h"
#include "commands.h"
#include "bootinfo.h"
#include "pmm.h"
#include "heap.h"
#include "idt.h"
#include "gdt.h"
#include "task.h"
#include "io.h"

#include "ps2.h"
#include "ahci.h"
#include "env.h"

// volatile uint32_t timer_ticks = 0;  //var

// function for calling pit on sent frequency.
void timer_init(uint32_t frequency) {
    uint32_t divisor = 1193182 / frequency; //1193182 is default pit freq for x86.
    outb(0x43, 0x36); // configurates timer
    outb(0x40, (uint8_t)(divisor & 0xFF));
    outb(0x40, (uint8_t)((divisor >> 8) & 0xFF));
}


void kernel_task_main() {
    int last_sec = -1;
    uint32_t last_rtc_tick = 0;
    extern volatile uint32_t system_ticks;
    for (;;) {
        int needs_redraw = 0;
        ps2_poll();
        if (terminal_dirty != 0) {
            terminal_dirty = 0;
            needs_redraw = 1;
        }
        if (mouse_dirty != 0) {
            mouse_dirty = 0;
            needs_redraw = 1;
        }

        if ((uint32_t)(system_ticks - last_rtc_tick) >= 10u) {
            last_rtc_tick = system_ticks;
            int y, m, d, h, min, sec;
            rtc_get_datetime(&y, &m, &d, &h, &min, &sec);
            if (sec != last_sec) {
                last_sec = sec;
                needs_redraw = 1;
            }
        }

        if (needs_redraw) {
            mouse_draw();
            vesa_swap_cursor();
        }
        asm volatile("hlt");
    }
}

void kmain(unsigned long mb_magic, unsigned long mb_info) {
    parse_multiboot((uint32_t)mb_magic, (uint32_t)mb_info);
    heap_init();
    init_gdt();
    init_idt();
    vesa_init_from_params(boot_fb_addr, boot_fb_width, boot_fb_height, boot_fb_bpp, boot_fb_pitch);
    extern uint32_t init_paging(uint32_t, uint32_t, uint32_t, uint32_t);
    uint32_t fb_virt = init_paging(boot_fb_addr, boot_fb_width, boot_fb_height, boot_fb_bpp);
    vesa_init_from_params(fb_virt, boot_fb_width, boot_fb_height, boot_fb_bpp, boot_fb_pitch);
    vesa_clear(0x000000);
    c_x = 0;
    c_y = 0;
    logo();
    klog("sysmsg: PAGING OK\n", 0x00FF00);
    klog("sysmsg: VESA OK %dx%dx%d\n", Wwidth(), Hheight(), boot_fb_bpp, 0x00FF00);
    ahci_init();
    klog("sysmsg: AHCI OK\n", 0x00FF00);
    drives();
    vfs_init();
    klog("sysmsg: FILESYSTEM OK\n", 0x00FF00);
    env_init();
    timer_init(1000); 
    init_multitasking();
    tss_allow_io_range(0x70, 2);
    tss_allow_io_range(0x1F0, 8);
    tss_allow_io_range(0x170, 8);
    create_task(kernel_task_main, 2);
    klog("sysmsg: MULTITASKING OK\n", 0x00FF00);
    ps2_init();
    klog("sysmsg: PS/2 OK\n", 0x00FF00);
    char *argv[] = { (char*)"time", NULL };
    klog("boot time:", 0x00FF00);
    cmd_time(1, argv);
    klog("\n");
    vesa_swap();
    terminal_show_prompt();
    asm volatile("sti");
    while (1) {
        asm volatile("hlt");
 
    }
}