
#include "vesa.h"
#include "font.h"
#include <stdint.h>
#include "string.h"
#include "pmm.h"
#include "ps2.h"
#include "paging.h"

int c_x = 0;
int c_y = 0;
int vesa_ready = 0;

static volatile uint8_t *lfb = 0;
static uint8_t *back = 0;
static uint32_t fb_width = 0;
static uint32_t fb_height = 0;
static uint32_t fb_bpp = 0;
static uint32_t fb_pitch = 0;
#define MOUSE_SIZE 5
#define MOUSE_BORDER 1
#define MOUSE_BOX (MOUSE_SIZE + 2 * MOUSE_BORDER)
static uint32_t mouse_under[MOUSE_BOX][MOUSE_BOX];
static int mouse_prev_x = -1, mouse_prev_y = -1;
static int mouse_has_saved = 0;

uint32_t Wwidth(void)  { return fb_width; }
uint32_t Hheight(void) { return fb_height; }
uint32_t Wpitch(void)  { return fb_pitch; }

void vesa_init_from_params(uint32_t phys_addr, uint32_t width, uint32_t height, uint32_t bpp, uint32_t pitch) {
    if (width == 0 || height == 0 || width > 8192 || height > 8192) {
        width = 1920; height = 1080; bpp = 32; pitch = width * 4;
    }
    lfb = (volatile uint8_t*)(uintptr_t)phys_addr;
    fb_width = width;
    fb_height = height;
    fb_bpp = bpp;
    fb_pitch = pitch ? pitch : (width * ((bpp + 7) / 8));
    back = (uint8_t *)P2V(0x800000);
    pmm_deinit_region(0x800000, fb_pitch * fb_height);
    vesa_ready = 1;
}

static void *vesa_memmove(void *dst, const void *src, uint32_t n) {
    uint8_t *d = (uint8_t*)dst;
    const uint8_t *s = (const uint8_t*)src;
    if (d == s || n == 0) return dst;

    if (d < s) {
        void *dest = d;
        const void *srcp = s;
        uint32_t words = n >> 2;
        uint32_t bytes = n & 3;
        asm volatile (
            "cld\n\t"
            "rep movsl\n\t"
            "mov %3, %%ecx\n\t"
            "rep movsb"
            : "+D"(dest), "+S"(srcp), "+c"(words)
            : "r"(bytes)
            : "memory"
        );
    } else {
        uint8_t *dest = d + n - 1;
        const uint8_t *srcp = s + n - 1;
        uint32_t count = n;
        asm volatile (
            "std\n\t"
            "rep movsb\n\t"
            "cld"
            : "+D"(dest), "+S"(srcp), "+c"(count)
            :
            : "memory"
        );
    }
    return dst;
}

static inline void put_pixel_32(int x, int y, uint32_t color) {
    if (x < 0 || (uint32_t)x >= fb_width || y < 0 || (uint32_t)y >= fb_height) return;
    uint32_t offset = (y * fb_pitch) + (x * (fb_bpp / 8));
    if (offset >= (fb_pitch * fb_height)) return;
    uint32_t *p = (uint32_t*)(back + offset);
    *p = color;
}

void vesa_draw_char(char c, int x, int y, uint32_t fg_color, uint32_t bg_color) {
    if (!vesa_ready || c < 0) return;
    for (int cy = 0; cy < 8; cy++) {
        unsigned char row = font8x8_basic[(int)c][cy];
        for (int cx = 0; cx < 8; cx++) {
            vesa_putpixel(x + cx, y + cy, (row & (1 << cx)) ? fg_color : bg_color);
        }
    }
}

void vesa_putpixel(int x, int y, uint32_t color) {
    if (!vesa_ready) return;
    if (x < 0 || (uint32_t)x >= fb_width || y < 0 || (uint32_t)y >= fb_height) return;
    if (fb_bpp == 32) put_pixel_32(x,y,color);
    else if (fb_bpp == 24) {
        uint8_t *p = (uint8_t*) ( (uintptr_t)back + (uintptr_t)y * fb_pitch + (uintptr_t)x * 4 );
        p[0] = color & 0xFF;
        p[1] = (color >> 8) & 0xFF;
        p[2] = (color >> 16) & 0xFF;
    } else if (fb_bpp == 8) {
        lfb[y * fb_pitch + x] = (uint8_t)color;
    }
}

void vesa_clear(uint32_t color) {
    if (!vesa_ready) return;
    vesa_draw_rec(0, 0, (int)fb_width, (int)fb_height, color);
    c_x = 0;
    c_y = 0;
}

void vesa_swap(void) {
    if (!vesa_ready || !back) return;
    memcpy((void*)lfb, (void*)back, fb_height * fb_pitch);
}

void vesa_scroll(int lines) {
    if (!vesa_ready) return;
    if (lines <= 0) return;
    if ((uint32_t)lines >= fb_height) {
        vesa_clear(0x000000);
        return;
    }
    uint32_t bytes = (uint32_t)lines * fb_pitch;
    uint32_t remaining = (fb_height - (uint32_t)lines) * fb_pitch;

    if (fb_bpp == 8) {
        vesa_memmove((void*)lfb, (void*)(lfb + bytes), remaining);
        memset((void*)(lfb + remaining), 0, bytes);
    } else {
        vesa_memmove(back, back + bytes, remaining);
        memset(back + remaining, 0, bytes);
        vesa_swap();
    }
}

void vesa_draw_rec(int x, int y, int width, int height, uint32_t col ) {
    if (!vesa_ready) return;
    int x0 = x, y0 = y, x1 = x + width, y1 = y + height;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if ((uint32_t)x1 > fb_width) x1 = (int)fb_width;
    if ((uint32_t)y1 > fb_height) y1 = (int)fb_height;
    if (x1 <= x0 || y1 <= y0) return;

    if (fb_bpp == 32) {
        for (int r = y0; r < y1; r++) {
            uint32_t *p = (uint32_t*)(back + (uint32_t)r * fb_pitch + (uint32_t)x0 * 4);
            for (int c = x0; c < x1; c++) *p++ = col;
        }
    } else {
        for (int r = y0; r < y1; r++) {
            for (int c = x0; c < x1; c++) vesa_putpixel(c, r, col);
        }
    }
}


static uint32_t vesa_get_backpixel(int x, int y) {
    if (x < 0 || (uint32_t)x >= fb_width || y < 0 || (uint32_t)y >= fb_height) return 0;
    if (fb_bpp == 8) {
        return lfb[y * fb_pitch + x];
    } else if (fb_bpp == 32) {
        return *(uint32_t*)(back + y * fb_pitch + x * 4);
    } else if (fb_bpp == 24) {
        uint8_t *p = back + y * fb_pitch + x * 4;
        return p[0] | (p[1] << 8) | (p[2] << 16);
    }
    return 0;
}

void mouse_draw() {
    if (!vesa_ready) return;
    if (mouse_has_saved) {
        for (int dy = 0; dy < MOUSE_BOX; dy++)
            for (int dx = 0; dx < MOUSE_BOX; dx++)
                vesa_putpixel(mouse_prev_x - MOUSE_BORDER + dx, mouse_prev_y - MOUSE_BORDER + dy, mouse_under[dy][dx]);
    }
    for (int dy = 0; dy < MOUSE_BOX; dy++)
        for (int dx = 0; dx < MOUSE_BOX; dx++)
            mouse_under[dy][dx] = vesa_get_backpixel(mouse_x - MOUSE_BORDER + dx, mouse_y - MOUSE_BORDER + dy);

    uint32_t border_color = (mouse_buttons & 0x07) ? 0xFF0000 : 0xFFFFFF;
    vesa_draw_rec(mouse_x - MOUSE_BORDER, mouse_y - MOUSE_BORDER, MOUSE_BOX, MOUSE_BORDER, border_color);
    vesa_draw_rec(mouse_x - MOUSE_BORDER, mouse_y + MOUSE_SIZE, MOUSE_BOX, MOUSE_BORDER, border_color);
    vesa_draw_rec(mouse_x - MOUSE_BORDER, mouse_y, MOUSE_BORDER, MOUSE_SIZE, border_color);
    vesa_draw_rec(mouse_x + MOUSE_SIZE, mouse_y, MOUSE_BORDER, MOUSE_SIZE, border_color);
    vesa_draw_rec(mouse_x, mouse_y, MOUSE_SIZE, MOUSE_SIZE, 0xFFFFFF);

    mouse_prev_x = mouse_x;
    mouse_prev_y = mouse_y;
    mouse_has_saved = 1;
}

#define CURSOR_BOX 10

void vesa_swap_cursor(void) {
    if (!vesa_ready) return;
    uint32_t under[CURSOR_BOX][CURSOR_BOX];
    int x0 = c_x > 0 ? c_x - 1 : 0;
    int y0 = c_y > 0 ? c_y - 1 : 0;
    int x1 = c_x + 8 < (int)fb_width ? c_x + 8 : (int)fb_width - 1;
    int y1 = c_y + 8 < (int)fb_height ? c_y + 8 : (int)fb_height - 1;

    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            under[y - y0][x - x0] = vesa_get_backpixel(x, y);
            if (x == x0) vesa_putpixel(x, y, 0xFF0000);
        }
    }
    vesa_swap();
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) vesa_putpixel(x, y, under[y - y0][x - x0]);
    }
}
