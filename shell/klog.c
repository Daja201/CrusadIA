#include "klog.h"
#include "string.h"
#include <stdarg.h>

static void put_char(char c, uint32_t color) {
    int right = (int)Wwidth() / 8 * 8;
    if (c == '\r') return;
    if (c == '\n') {
        c_x = 0;
        c_y += 8;
    } else if (c == '\b') {
        if (c_x >= 8) {
            c_x -= 8;
        } else if (c_y >= 8) {
            c_x = right - 8;
            c_y -= 8;
        }
        vesa_draw_char(' ', c_x, c_y, color, 0x000000);
    } else {
        vesa_draw_char(c, c_x, c_y, color, 0x000000);
        c_x += 8;
        if (c_x >= right) {
            c_x = 0;
            c_y += 8;
        }
    }
    if (c_y + 8 > (int)Hheight()) {
        vesa_scroll(8);
        c_y -= 8;
    }
}

static void put_field(const char *s, int width, uint32_t color) {
    for (int pad = width - (int)strlen(s); pad > 0; pad--) put_char(' ', color);
    while (*s) put_char(*s++, color);
}

void klog_(int argc, const char *fmt, ...) { //up to 8 params
    va_list args, scan;
    va_start(args, fmt);
    va_copy(scan, args);

    int used = 0;
    for (const char *p = fmt; *p; p++) {
        if (*p != '%') continue;
        do p++; while (*p >= '0' && *p <= '9');
        if (!*p) break;
        if (*p == 'd' || *p == 'x' || *p == 's' || *p == 'c') {
            (void)va_arg(scan, uint32_t);
            used++;
        }
    }
    uint32_t color = argc - 1 > used ? va_arg(scan, uint32_t) : 0xFFFFFF;
    va_end(scan);

    for (const char *p = fmt; *p; p++) {
        if (*p != '%') {
            put_char(*p, color);
            continue;
        }
        int width = 0;
        for (p++; *p >= '0' && *p <= '9'; p++) width = width * 10 + (*p - '0');
        if (!*p) break;
        char buf[32];
        const char *s = buf;
        if (*p == 'd') {
            itoa(va_arg(args, int), buf, 10);
        } else if (*p == 'x') {
            itoa(va_arg(args, uint32_t), buf, 16);
        } else if (*p == 's') {
            s = va_arg(args, const char *);
            if (!s) s = "(null)";
        } else if (*p == 'c') {
            buf[0] = (char)va_arg(args, int);
            buf[1] = 0;
        } else {
            s = *p == '%' ? "%" : "<?>";
        }
        put_field(s, width, color);
    }
    va_end(args);
}

void logo(void) {
    klog(
         "                                                                                                                        \n"
         "     __                                                                                                                 \n"
         "   ,/ _~.                          |\\                    ,-||-,     -_-/      ------          Welcome to Crusader OS   \n"
         "  (' /|                       _     \\\\                  ('|||  )   (_ /         ||            An hobby operating system\n"
         " ((  ||   ,._-_ \\\\ \\\\  _-_,  < \\,  / \\\\  _-_  ,._-_    (( |||--)) (_ --_   |    ||    |       made by:                 \n"
         " ((  ||    ||   || || ||_.   /-|| || || || \\\\  ||      (( |||--))   --_ )  |====[]====|       David Zapletal           \n"
         "  ( / |    ||   || ||  ~ || (( || || || ||/    ||       ( / |  )   _/  ))  |    ||    |                                \n"
         "   \\____-  \\\\,  \\\\/\\\\ ,-_-   \\/\\\\  \\\\/  \\\\,/   \\\\,       -____-   (_-_-         ||                                     \n"
         "                                                                              ------                                   \n"
         "                                DEUS VULT                                                                              \n"
         "                                                                                                                       \n"
         "                          Made by github:Daja201                                                                       \n"
         "                                                                                                                       \n",
         0xFF0000);
}
