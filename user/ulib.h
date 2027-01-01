#ifndef ULIB_H
#define ULIB_H
#include <stdint.h>
#include <stddef.h>

#define O_RDONLY 0x0000
#define O_WRONLY 0x0001
#define O_RDWR   0x0002
#define O_CREAT  0x0040
#define O_TRUNC  0x0200
#define O_APPEND 0x0400
#define O_EXCL   0x0800

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

uint32_t syscall3(uint32_t n, uint32_t a, uint32_t b, uint32_t c);
void sys_exit(void) __attribute__((noreturn));
long sys_write(const void* buf, size_t len);
void sys_yield(void);
int sys_open(const char* path, int flags);
int sys_close(int fd);
long sys_read(int fd, void* buf, size_t count);
long sys_fwrite(int fd, const void* buf, size_t count);
long sys_lseek(int fd, long offset, int whence);
int sys_unlink(const char* path);
int sys_mkdir(const char* path);
uint32_t sys_brk(uint32_t new_break);
int sys_spawn(const char* path, char* const argv[], int argc);
uint32_t sys_gettime(void);

void* memcpy(void* dst, const void* src, size_t n);
void* memset(void* dst, int c, size_t n);
int memcmp(const void* a, const void* b, size_t n);
size_t strlen(const char* s);
void secure_zero(void* p, size_t n);

void print(const char* s);
void print_hex(const void* data, size_t len);
int readline(char* buf, size_t max);

#endif
