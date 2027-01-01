#include "ulib.h"

void print(const char* s) {
    sys_write(s, strlen(s));
}

void print_hex(const void* data, size_t len) {
    static const char digits[] = "0123456789abcdef";
    const uint8_t* p = (const uint8_t*)data;
    char buf[64];
    size_t n = 0;
    for (size_t i = 0; i < len; i++) {
        buf[n++] = digits[p[i] >> 4];
        buf[n++] = digits[p[i] & 0x0F];
        if (n == sizeof(buf)) {
            sys_write(buf, n);
            n = 0;
        }
    }
    if (n) sys_write(buf, n);
}

int readline(char* buf, size_t max) {
    if (!buf || max == 0) return -1;
    size_t n = 0;
    for (;;) {
        char c;
        if (sys_read(0, &c, 1) != 1) return -1;
        if (c == '\n') {
            sys_write("\n", 1);
            break;
        }
        if (c == 0x08) {
            if (n > 0) {
                n--;
                sys_write("\b", 1);
            }
            continue;
        }
        if (n + 1 >= max) continue;
        buf[n++] = c;
        sys_write(&c, 1);
    }
    buf[n] = 0;
    return (int)n;
}
