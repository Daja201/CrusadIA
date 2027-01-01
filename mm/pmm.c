#include "pmm.h"
#include "string.h"
#include "paging.h"

static uint32_t pmm_bitmap[PMM_MAX_BLOCKS / 32]; //1bit for 4KB
static uint32_t pmm_used_blocks = 0;
static uint32_t pmm_next_hint = 0;

static inline void bitmap_set(int bit) {
    pmm_bitmap[bit / 32] |= (1 << (bit % 32));
}

static inline void bitmap_clear(int bit) {
    pmm_bitmap[bit / 32] &= ~(1 << (bit % 32));
}

static inline int bitmap_test(int bit) {
    return pmm_bitmap[bit / 32] & (1 << (bit % 32));
}

void pmm_init() { //sets whole mem to "1"
    memset(pmm_bitmap, 0xFF, sizeof(pmm_bitmap));
    pmm_used_blocks = PMM_MAX_BLOCKS;
}

void pmm_init_region(uint32_t base_addr, uint32_t size) { //mark usable "0"
    uint32_t align = base_addr / PMM_BLOCK_SIZE;
    uint32_t blocks = size / PMM_BLOCK_SIZE;
    for (uint32_t i = 0; i < blocks; i++) {
        uint32_t bit = align + i;
        if (bit >= PMM_MAX_BLOCKS) break;
        if (bitmap_test(bit)) {
            bitmap_clear(bit);
            pmm_used_blocks--;
        }
    }
    bitmap_set(0); 
}

void pmm_deinit_region(uint32_t base_addr, uint32_t size) { //mark unusable "1" :D
    uint32_t align = base_addr / PMM_BLOCK_SIZE;
    uint32_t blocks = size / PMM_BLOCK_SIZE;

    for (uint32_t i = 0; i < blocks; i++) {
        uint32_t bit = align + i;
        if (bit >= PMM_MAX_BLOCKS) break;
        if (!bitmap_test(bit)) {
            bitmap_set(bit);
            pmm_used_blocks++;
        }
    }
}

uint32_t pmm_count_mem() { //cmd_mem backend
    uint32_t free_blocks = PMM_MAX_BLOCKS - pmm_used_blocks;
    return free_blocks * 4; 
}

void* pmm_alloc_block() { //allocator, bitmap O(n)
    uint32_t start_word = pmm_next_hint / 32;
    for (uint32_t pass = 0; pass < 2; pass++) {
        uint32_t begin = (pass == 0) ? start_word : 0;
        uint32_t end = (pass == 0) ? (PMM_MAX_BLOCKS / 32) : start_word;
        for (uint32_t i = begin; i < end; i++) {
            if (pmm_bitmap[i] != 0xFFFFFFFF) {
                for (int j = 0; j < 32; j++) {
                    int bit = i * 32 + j;
                    if (!bitmap_test(bit)) {
                        bitmap_set(bit);
                        pmm_used_blocks++;
                        pmm_next_hint = (uint32_t)bit;
                        memset(P2V(bit * PMM_BLOCK_SIZE), 0, PMM_BLOCK_SIZE);
                        return (void*)(bit * PMM_BLOCK_SIZE);
                    }
                }
            }
        }
    }
    return 0;
}

void pmm_free_block(void* addr) { //marks unused back "0"
    uint32_t block = (uint32_t)addr / PMM_BLOCK_SIZE;
    if (block >= PMM_MAX_BLOCKS) return;
    if (!bitmap_test(block)) return;
    memset(P2V(block * PMM_BLOCK_SIZE), 0, PMM_BLOCK_SIZE);
    bitmap_clear(block);
    if (pmm_used_blocks > 0) pmm_used_blocks--;
    if (block < pmm_next_hint) pmm_next_hint = block;
}