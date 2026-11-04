#include "klog.h"
#include "app.h"
#include "string.h"
#include "terminal.h"
#include "vesa.h"
#include "vfs.h"
#include "focus.h"
#include "ring3fs.h"
#include "fcntl.h"

#define SCRIBER_BUF_SIZE 16384
#define SCRIBER_FNAME_SIZE 32
#define SCRIBER_MODE_EDIT 0
#define SCRIBER_MODE_MENU 1
#define SCRIBER_MODE_FNAME 2
#define SCRIBER_BAR_H 16
#define SCRIBER_MAX_ROWS 600

static char *scriber_buf = NULL;
static int scriber_len = 0;
static int scriber_pos = 0;
static int scriber_mode = SCRIBER_MODE_EDIT;
static char scriber_fname[SCRIBER_FNAME_SIZE];
static int scriber_fname_len = 0;
static int scriber_row_starts[SCRIBER_MAX_ROWS];
static int scriber_row_count = 0;
static int scriber_top_row = 0;
static int scriber_focus_id = -1;

void app(const char *app_name, const char *attrib) {
    if (strcmp(app_name, "scriber") == 0) {
        app_scriber(attrib);
    }
    else {
        kklog("Srr bro no app with this name");
    }
}


static int scriber_cap = 0;

static void scriber_ensure_cap(int needed) {
    if (needed <= scriber_cap) return;
    int newcap = scriber_cap ? scriber_cap * 2 : 16384;
    while (newcap < needed) newcap *= 2;
    scriber_buf = realloc(scriber_buf, newcap);
    scriber_cap = newcap;
}

static int scriber_line_start(int idx) {
    while (idx > 0 && scriber_buf[idx - 1] != '\n') idx--;
    return idx;
}

static int scriber_line_end(int idx) {
    while (idx < scriber_len && scriber_buf[idx] != '\n') idx++;
    return idx;
}

static void scriber_move_up(void) {
    int ls = scriber_line_start(scriber_pos);
    if (ls == 0) return;
    int col = scriber_pos - ls;
    int prev_end = ls - 1;
    int prev_start = scriber_line_start(prev_end);
    int prev_len = prev_end - prev_start;
    int newcol = col < prev_len ? col : prev_len;
    scriber_pos = prev_start + newcol;
}

static void scriber_move_down(void) {
    int ls = scriber_line_start(scriber_pos);
    int le = scriber_line_end(scriber_pos);
    if (le >= scriber_len) return;
    int col = scriber_pos - ls;
    int next_start = le + 1;
    int next_end = scriber_line_end(next_start);
    int next_len = next_end - next_start;
    int newcol = col < next_len ? col : next_len;
    scriber_pos = next_start + newcol;
}

static void scriber_insert(char c) {
    scriber_ensure_cap(scriber_len + 2);
    for (int i = scriber_len; i > scriber_pos; i--) {
        scriber_buf[i] = scriber_buf[i - 1];
    }
    scriber_buf[scriber_pos] = c;
    scriber_len++;
    scriber_pos++;
}

static void scriber_backspace(void) {
    if (scriber_pos == 0) return;
    for (int i = scriber_pos - 1; i < scriber_len - 1; i++) {
        scriber_buf[i] = scriber_buf[i + 1];
    }
    scriber_len--;
    scriber_pos--;
}

static void scriber_draw_text(const char *s, int x, int y, uint32_t color) {
    while (*s) {
        vesa_draw_char_34(*s, x, y, color, 0x000000);
        x += 8;
        s++;
    }
}

static void scriber_build_rows(void) {
    scriber_row_count = 0;
    scriber_row_starts[scriber_row_count++] = 0;
    int x = 1;
    int last_space = -1;
    int row_start = 0;
    for (int i = 0; i < scriber_len; i++) {
        char c = scriber_buf[i];
        if (c == '\n') {
            x = 1; last_space = -1; row_start = i + 1;
            if (scriber_row_count < SCRIBER_MAX_ROWS) scriber_row_starts[scriber_row_count++] = row_start;
            continue;
        }
        if (c == ' ') last_space = i;
        x += 8;
        if (x > (int)Wwidth() - 8) {
            int breakpoint = (last_space > row_start) ? last_space + 1 : i;
            row_start = breakpoint;
            x = 1; last_space = -1;
            if (scriber_row_count < SCRIBER_MAX_ROWS) scriber_row_starts[scriber_row_count++] = row_start;
            if (breakpoint <= i) i = breakpoint - 1;
        }
    }
}

static int scriber_row_of(int idx) {
    int row = 0;
    for (int i = 0; i < scriber_row_count; i++) {
        if (scriber_row_starts[i] <= idx) row = i;
        else break;
    }
    return row;
}

static void scriber_adjust_scroll(void) {
    int view_h = (int)Hheight() - SCRIBER_BAR_H;
    int max_rows = view_h / 8;
    int cur_row = scriber_row_of(scriber_pos);
    if (cur_row < scriber_top_row) {
        scriber_top_row = cur_row;
    }
    if (cur_row > scriber_top_row + max_rows - 1) {
        scriber_top_row = cur_row - max_rows + 1;
    }
    if (scriber_top_row < 0) scriber_top_row = 0;
    if (scriber_top_row > scriber_row_count - 1) scriber_top_row = scriber_row_count - 1;
}

static void scriber_redraw(void) {
    scriber_build_rows();
    scriber_adjust_scroll();
    int view_h = (int)Hheight() - SCRIBER_BAR_H;
    vesa_draw_rec(0, 0, Wwidth(), view_h, 0x000000);
    int start = scriber_row_starts[scriber_top_row];
    int x = 1, y = 1;
    int cur_x = 1, cur_y = 1;
    for (int i = start; i <= scriber_len; i++) {
        if (i == scriber_pos) {
            cur_x = x;
            cur_y = y;
        }
        if (i == scriber_len) break;
        char c = scriber_buf[i];
        if (c == '\n') {
            x = 1;
            y += 8;
            continue;
        }
        vesa_draw_char_34(c, x, y, 0xFFFFFF, 0x000000);
        x += 8;
        if (x > (int)Wwidth() - 8) {
            x = 1;
            y += 8;
        }
        if (y > view_h - 8) break;
    }
    vesa_draw_rec(cur_x, cur_y + 1, 3, 7, 0xFFFF00);
}

static void scriber_draw_menu(void) {
    int bar_y = (int)Hheight() - SCRIBER_BAR_H;
    vesa_draw_rec(0, bar_y, Wwidth(), SCRIBER_BAR_H, 0x202020);
    scriber_draw_text("ESC:resume  s:save  d:discard", 8, bar_y + 4, 0xFFFF00);
}

static void scriber_draw_fname(void) {
    int bar_y = (int)Hheight() - SCRIBER_BAR_H;
    vesa_draw_rec(0, bar_y, Wwidth(), SCRIBER_BAR_H, 0x202020);
    scriber_draw_text("filename (enter to save, esc to cancel): ", 8, bar_y + 4, 0xFFFF00);
    char tmp[SCRIBER_FNAME_SIZE + 1];
    for (int i = 0; i < scriber_fname_len; i++) tmp[i] = scriber_fname[i];
    tmp[scriber_fname_len] = 0;
    scriber_draw_text(tmp, 8 + 42 * 8, bar_y + 4, 0xFFFFFF);
}

static void scriber_exit(void) {
    scriber_len = 0;
    scriber_pos = 0;
    scriber_fname_len = 0;
    scriber_mode = SCRIBER_MODE_EDIT;
    scriber_top_row = 0;
    screen_appmode();
    focus_pop();
    vesa_clear(0x000000);
    c_x = 0;
    c_y = 0;
    terminal_show_prompt();
}

static void scriber_load(const char *path) {
    scriber_len = 0;
    scriber_pos = 0;
    vfs_stat_t st;
    if (vfs_stat(path, &st) == VFS_OK && !st.is_dir) {
        scriber_ensure_cap((int)st.size + 1);
    } else {
        scriber_ensure_cap(16384);
    }
    int fd = r3_open(path, O_RDONLY);
    if (fd >= 0) {
        long n = r3_read(fd, scriber_buf, scriber_cap - 1);
        r3_close(fd);
        if (n > 0) scriber_len = (int)n;
    }
    strncpy(scriber_fname, path, SCRIBER_FNAME_SIZE - 1);
    scriber_fname_len = (int)strlen(scriber_fname);
}

static void scriber_save(void) {
    if (scriber_fname_len == 0) {
        scriber_mode = SCRIBER_MODE_MENU;
        scriber_draw_menu();
        return;
    }
    scriber_fname[scriber_fname_len] = 0;
    vfs_write_file(scriber_fname, scriber_buf, (uint32_t)scriber_len, "scb", 0);
    scriber_exit();
}

void app_scriber(const char *path) {
    if (path && strlen(path) > 0) {
        scriber_load(path);
    } else {
        scriber_ensure_cap(16384);
        scriber_len = 0;
        scriber_pos = 0;
        scriber_fname_len = 0;
    }
    scriber_mode = SCRIBER_MODE_EDIT;
    scriber_top_row = 0;
    if (scriber_focus_id < 0) {
        scriber_focus_id = focus_register(scriber_key, 0, "scriber");
    }
    vesa_clear(0x000000);
    screen_appmode();
    focus_push(scriber_focus_id);
    scriber_redraw();
}

void scriber_key(char c, void *ctx) {
    (void)ctx;
    if (scriber_mode == SCRIBER_MODE_MENU) {
        if (c == ARROW_ESC) {
            scriber_mode = SCRIBER_MODE_EDIT;
            scriber_redraw();
            return;
        }
        if (c == 's') {
            scriber_mode = SCRIBER_MODE_FNAME;
            scriber_fname_len = 0;
            scriber_draw_fname();
            return;
        }
        if (c == 'd') {
            scriber_exit();
            return;
        }
        return;
    }

    if (scriber_mode == SCRIBER_MODE_FNAME) {
        if (c == ARROW_ESC) {
            scriber_mode = SCRIBER_MODE_MENU;
            scriber_draw_menu();
            return;
        }
        if (c == '\n') {
            scriber_save();
            return;
        }
        if (c == '\b') {
            if (scriber_fname_len > 0) scriber_fname_len--;
            scriber_draw_fname();
            return;
        }
        if (c >= 32 && c < 127 && scriber_fname_len < SCRIBER_FNAME_SIZE - 1) {
            scriber_fname[scriber_fname_len++] = c;
            scriber_draw_fname();
        }
        return;
    }

    if (c == 0) return;

    if (c == ARROW_UP) {
        scriber_move_up();
        scriber_redraw();
        return;
    }

    if (c == ARROW_DOWN) {
        scriber_move_down();
        scriber_redraw();
        return;
    }

    if (c == ARROW_LEFT) {
        if (scriber_pos > 0) scriber_pos--;
        scriber_redraw();
        return;
    }

    if (c == ARROW_RIGHT) {
        if (scriber_pos < scriber_len) scriber_pos++;
        scriber_redraw();
        return;
    }

    if (c == ARROW_ESC) {
        scriber_mode = SCRIBER_MODE_MENU;
        scriber_draw_menu();
        return;
    }

    if (c == '\b') {
        scriber_backspace();
        scriber_redraw();
        return;
    }

    if (c == KEY_HOME) { scriber_pos = scriber_line_start(scriber_pos); scriber_redraw(); return; }
    if (c == KEY_END)  { scriber_pos = scriber_line_end(scriber_pos); scriber_redraw(); return; }
    if (c == KEY_PGUP) { for (int i=0;i<20;i++) scriber_move_up();   scriber_redraw(); return; }
    if (c == KEY_PGDN) { for (int i=0;i<20;i++) scriber_move_down(); scriber_redraw(); return; }

    scriber_insert(c);
    scriber_redraw();
}