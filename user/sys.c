#include "ulib.h"

#define SYS_EXIT         1
#define SYS_WRITE        2
#define SYS_YIELD        3
#define SYS_COSFS_OPEN   4
#define SYS_COSFS_CLOSE  5
#define SYS_COSFS_READ   6
#define SYS_COSFS_WRITE  7
#define SYS_COSFS_LSEEK  8
#define SYS_COSFS_UNLINK 9
#define SYS_COSFS_MKDIR  10
#define SYS_BRK          18
#define SYS_SPAWN        19
#define SYS_GETTIME      20

uint32_t syscall3(uint32_t n, uint32_t a, uint32_t b, uint32_t c) {
    uint32_t r;
    asm volatile("int $0x80" : "=a"(r) : "a"(n), "b"(a), "c"(b), "d"(c) : "memory");
    return r;
}

void sys_exit(void) {
    syscall3(SYS_EXIT, 0, 0, 0);
    for (;;) {}
}

long sys_write(const void* buf, size_t len) {
    return (long)syscall3(SYS_WRITE, (uint32_t)buf, len, 0);
}

void sys_yield(void) {
    syscall3(SYS_YIELD, 0, 0, 0);
}

int sys_open(const char* path, int flags) {
    return (int)syscall3(SYS_COSFS_OPEN, (uint32_t)path, (uint32_t)flags, 0);
}

int sys_close(int fd) {
    return (int)syscall3(SYS_COSFS_CLOSE, (uint32_t)fd, 0, 0);
}

long sys_read(int fd, void* buf, size_t count) {
    return (long)syscall3(SYS_COSFS_READ, (uint32_t)fd, (uint32_t)buf, count);
}

long sys_fwrite(int fd, const void* buf, size_t count) {
    return (long)syscall3(SYS_COSFS_WRITE, (uint32_t)fd, (uint32_t)buf, count);
}

long sys_lseek(int fd, long offset, int whence) {
    return (long)syscall3(SYS_COSFS_LSEEK, (uint32_t)fd, (uint32_t)offset, (uint32_t)whence);
}

int sys_unlink(const char* path) {
    return (int)syscall3(SYS_COSFS_UNLINK, (uint32_t)path, 0, 0);
}

int sys_mkdir(const char* path) {
    return (int)syscall3(SYS_COSFS_MKDIR, (uint32_t)path, 0, 0);
}

uint32_t sys_brk(uint32_t new_break) {
    return syscall3(SYS_BRK, new_break, 0, 0);
}

int sys_spawn(const char* path, char* const argv[], int argc) {
    return (int)syscall3(SYS_SPAWN, (uint32_t)path, (uint32_t)argv, (uint32_t)argc);
}

uint32_t sys_gettime(void) {
    return syscall3(SYS_GETTIME, 0, 0, 0);
}
