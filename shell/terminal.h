#ifndef TERMINAL_H
#define TERMINAL_H
#define CMD_BUF_SIZE 32768
#define ARROW_UP 1
#define ARROW_DOWN 2
#define ARROW_ESC 3
#define ARROW_LEFT 4
#define ARROW_RIGHT 5

extern volatile int terminal_dirty;
void terminal_key(char c);
void terminal_show_prompt(void);
void stdin_feed(char c);
int stdin_getc(void);
#endif
