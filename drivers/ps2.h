#ifndef PS2_H
#define PS2_H
#include <stdint.h>

void ps2_init(void);
void ps2_poll(void);
int ps2_keyboard_present(void);
int ps2_mouse_present(void);
void mouse_apply_motion(int dx, int dy, uint8_t buttons);
int mouse_poll_click(int* out_x, int* out_y);
extern volatile int mouse_dirty;
extern int mouse_x;
extern int mouse_y;
extern uint8_t mouse_buttons;

#endif
