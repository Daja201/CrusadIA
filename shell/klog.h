#ifndef KLOG_H
#define KLOG_H
#include "vesa.h"
#include <stdint.h>
void klog(const char *msg);
void klogol(const char *msg, uint32_t color);
void kklog(const char *msg);
void klogf(const char *fmt, ...);
void kklogf(const char *fmt, ...);
void logo(void);
void klog_color(const char* msg, uint32_t color);
void kklog_color(const char* msg, uint32_t color);
void klogf_color(const char *fmt, uint32_t color, ...);
void kklogf_color(const char *fmt, uint32_t color, ...);
void cursor(char func);
void klog_status(const char *status_str, uint32_t color);
#endif