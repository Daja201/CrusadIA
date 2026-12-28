#ifndef SYSCALL_H
#define SYSCALL_H
#include <stdint.h>
#include "idt.h"

#define SYS_EXIT  1
#define SYS_WRITE 2
#define SYS_YIELD 3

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

uint32_t syscall_dispatch(registers_t *regs);

#endif
