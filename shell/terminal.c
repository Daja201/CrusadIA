#include "terminal.h"
#include "commands.h"
#include "klog.h"
#include "string.h"

#define HISTORY_SIZE 16

char g_current_path[64] = "";

static char cmd_buf[CMD_BUF_SIZE];
static int cmd_len = 0;
static int cmd_pos = 0;
static int start_x = 0;
static int start_y = 0;

static char history[HISTORY_SIZE][CMD_BUF_SIZE];
static int history_count = 0;
static int history_pos = 0;

#define STDIN_RING_SIZE 256
static char stdin_ring[STDIN_RING_SIZE];
static int stdin_head = 0;
static int stdin_tail = 0;
volatile int terminal_dirty = 0;

void stdin_feed(char c) {
    if (c < 0x20 && c != '\n' && c != '\t' && c != 0x08) return;
    int next = (stdin_head + 1) % STDIN_RING_SIZE;
    if (next == stdin_tail) return;
    stdin_ring[stdin_head] = c;
    stdin_head = next;
}

int stdin_getc(void) {
    if (stdin_tail == stdin_head) return -1;
    char c = stdin_ring[stdin_tail];
    stdin_tail = (stdin_tail + 1) % STDIN_RING_SIZE;
    return (int)(unsigned char)c;
}

static void redraw(int erase) {
    c_x = start_x;
    c_y = start_y;
    klog("%s", cmd_buf);
    for (int i = 0; i < erase; i++) klog(" ");

    int cells = (int)Wwidth() / 8;
    int col = start_x / 8;
    start_y = c_y - (col + cmd_len + erase) / cells * 8;
    c_x = (col + cmd_pos) % cells * 8;
    c_y = start_y + (col + cmd_pos) / cells * 8;
}

static void set_line(const char* line) {
    int old_len = cmd_len;
    strcpy(cmd_buf, line);
    cmd_len = cmd_pos = strlen(cmd_buf);
    redraw(old_len > cmd_len ? old_len - cmd_len : 0);
}

void execute_command(char* line) {
    char* argv[8];
    int argc = 0;
    char* p = line;
    if (line == NULL || line[0] == '\0') {
        return;
    }
    while (*p && argc < 8) {
        while (*p == ' ') p++;
        if (!*p) break;
        argv[argc++] = p;
        while (*p && *p != ' ') p++;
        if (*p) *p++ = 0;
    }
    if (argc == 0) {
        return;
    }
    for (int i = 0; i < command_count; i++) { 
        if (strcmp(argv[0], commands[i].name) == 0) {
            commands[i].func(argc, argv);
            return;
        }
    }
    klog("sorry buddy we don't know this one\n");
}

static void history_add(const char* cmd) {
    if (cmd[0] != '\0' && (history_count == 0 || strcmp(history[history_count - 1], cmd) != 0)) {
        if (history_count == HISTORY_SIZE) {
            for (int i = 1; i < HISTORY_SIZE; i++) strcpy(history[i - 1], history[i]);
            history_count--;
        }
        strcpy(history[history_count++], cmd);
    }
    history_pos = history_count;
}

void terminal_show_prompt(void) {
    klog("CRUSADER%s>> ", g_current_path, 0xFFFF00);
    start_x = c_x;
    start_y = c_y;
    cmd_len = cmd_pos = 0;
    cmd_buf[0] = 0;
}

static void submit(void) {
    cmd_pos = cmd_len;
    redraw(0);
    klog("\n");
    history_add(cmd_buf);
    execute_command(cmd_buf);
    terminal_show_prompt();
}

void terminal_key(char c) {
    terminal_dirty = 1;
    if (c == 0 || c == ARROW_ESC) return;

    if (cmd_len == 0) {
        start_x = c_x;
        start_y = c_y;
    }

    if (c == '\n') {
        submit();
    } else if (c == ARROW_UP) {
        if (history_count == 0) return;
        if (history_pos > 0) history_pos--;
        set_line(history[history_pos]);
    } else if (c == ARROW_DOWN) {
        if (history_count == 0) return;
        if (history_pos < history_count) history_pos++;
        set_line(history_pos < history_count ? history[history_pos] : "");
    } else if (c == ARROW_LEFT || c == ARROW_RIGHT) {
        int next = cmd_pos + (c == ARROW_LEFT ? -1 : 1);
        if (next < 0 || next > cmd_len) return;
        cmd_pos = next;
        redraw(0);
    } else if (c == '\b') {
        if (cmd_pos == 0) return;
        for (int i = cmd_pos - 1; i < cmd_len; i++) cmd_buf[i] = cmd_buf[i + 1];
        cmd_len--;
        cmd_pos--;
        redraw(1);
    } else if (cmd_len < CMD_BUF_SIZE - 1) {
        for (int i = cmd_len + 1; i > cmd_pos; i--) cmd_buf[i] = cmd_buf[i - 1];
        cmd_buf[cmd_pos++] = c;
        cmd_len++;
        redraw(0);
    }
}
