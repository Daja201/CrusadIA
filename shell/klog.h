#ifndef KLOG_H
#define KLOG_H
#include "vesa.h"
#include <stdint.h>

#define KLOG_ARGC(_1, _2, _3, _4, _5, _6, _7, _8, n, ...) n
#define klog(...) klog_(KLOG_ARGC(__VA_ARGS__, 8, 7, 6, 5, 4, 3, 2, 1), __VA_ARGS__)

void klog_(int argc, const char *fmt, ...);
void logo(void);
#endif
