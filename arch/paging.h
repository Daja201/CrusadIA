#ifndef PAGING_H
#define PAGING_H
#include <stdint.h>
#define KERNEL_BASE 0xC0000000u
#define KERNEL_DIRECT_MAX 0x38000000u
#define KERNEL_MMIO_BASE 0xF8000000u
#define P2V(p) ((void*)((uint32_t)(p) + KERNEL_BASE))
#define V2P(v) ((uint32_t)(v) - KERNEL_BASE)
extern uint32_t* page_directory;
void map_page(uint32_t phys, uint32_t virt, uint32_t flags);
int map_page_dir(uint32_t* dir, uint32_t phys, uint32_t virt, uint32_t flags);
void unmap_page_dir(uint32_t* dir, uint32_t virt);
uint32_t* clone_kernel_page_directory(void);
void switch_page_directory(uint32_t* dir);
void* map_mmio(uint32_t phys, uint32_t size, uint32_t flags);
uint32_t init_paging(uint32_t fb_phys_addr, uint32_t fb_width, uint32_t fb_height, uint32_t fb_bpp);
#endif
