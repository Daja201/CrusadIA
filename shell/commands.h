#ifndef COMMANDS_H
#define COMMANDS_H
#include "string.h"
#include <stdint.h>

typedef void (*cmd_func_t)(int argc, char** argv);
typedef struct {
    const char* name;
    cmd_func_t func;
} command_t;

extern command_t commands[];
extern int command_count;
extern uint8_t timezone;
void cmd_time(int argc, char** argv);
void drives(void);
#endif
