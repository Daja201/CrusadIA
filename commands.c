#include "commands.h"
#include "terminal.h"
#include "string.h"
#include "part.h"
#include <stdint.h>
#include "reboot.h"
#include "diskinfo.h"
#include "vfs.h"
#include "fcntl.h"
#include "library.h"
#include "klog.h"
#include "string.h"
#include "rtc.h"
#include "vesa.h"
#include "pmm.h"
#include "pci.h"
#include "app.h"
#include "ac97.h"
#include "speaker.h"
#include "task.h"
#include "usb.h"
#include "usbhid.h"
#include "pl2303.h"
#include "pump.h"
#include "serial.h"
#include "tccport/tcc_kernel.h"
#include "elf.h"
#include "ring3fs.h"
#include "unistd.h"
#include "env.h"

#define CHUNK_SIZE 65532
void cmd_cd(int argc, char** argv);
void cmd_dl(int argc, char** argv);
void cmd_mf(int argc, char** argv);
void cmd_wr(int argc, char** argv);
void cmd_umount(int argc, char** argv);
void cmd_setroot(int argc, char** argv);
void cmd_exec(int argc, char** argv);
void cmd_export(int argc, char** argv);
void cmd_unset(int argc, char** argv);
void cmd_printenv(int argc, char** argv);
void cmd_sqlite(int argc, char** argv);
extern uint32_t pci_config_read(uint8_t bus, uint8_t device, uint8_t function, uint8_t offset);
extern void pci_config_write(uint8_t bus, uint8_t device, uint8_t function, uint8_t offset, uint32_t value);

static uint8_t wav_audio_buffer[65536] __attribute__((aligned(8)));
static uint8_t streaming_buffer[CHUNK_SIZE] __attribute__((aligned(8)));

struct ac97_bdl_entry {
    uint32_t buffer_addr;
    uint16_t length;
    uint16_t flags;
} __attribute__((packed));

static struct ac97_bdl_entry bdl[1] __attribute__((aligned(8)));
static int16_t audio_buffer[32000];

#define CHUNK_SECTORS 128
static uint8_t raw_wav_buffer[CHUNK_SECTORS * 512] __attribute__((aligned(8)));

void cmd_help(int argc, char** argv) {
    kklog_color("Welcome to Crusader OS made by David Zapletal", 0xFF0000);
    kklog_color("Source code shoould be available on: https://github.com/Daja201/Crusader-OS-v03", 0xFF0000);
    kklog_color("Feel free to copy and change source code for yourself.", 0xFF0000);
    kklog_color("Run command: 'lib' for info about commands and whole system.", 0xFF0000);
}

void busy_ms(int ms) {
    volatile unsigned int iter = 8000 * ms;
    for (volatile unsigned int i = 0; i < iter; i++) asm volatile ("nop");
}

void cmd_cow(int argc, char** argv) {
    uint32_t screen_width = Wwidth();
    uint32_t screen_height = Hheight();
    vesa_clear(0x000000);
    vesa_draw_rec(0, screen_height - 10, screen_width, 10, 0x00FF00);
    vesa_swap();
    const char *cow[] = {
        "          (__) ",
        "          (oo) ",
        "   /-------\\/  ",
        "  / |     ||   ",
        " +  ||----||   ",
        "    ^^    ^^   "
    };
    const int cow_lines = 6;
    const int char_w = 8;
    const int char_h = 8;
    int cow_width_px = 15 * char_w;
    int x_start = ((int)screen_width - cow_width_px) / 2;
    if (x_start < 0) x_start = 0;
    int top_y = 10;
    int bottom_y = (int)screen_height - 60;
    const int frames_per_jump = 30;
    const int ms_per_frame = 60;
    int prev_y = top_y;

    for (int iteration = 0; iteration < 10; iteration++) {
        for (int step = 0; step <= frames_per_jump; step++) {
            int current_y = top_y + ((bottom_y - top_y) * step / frames_per_jump);
            vesa_draw_rec(x_start, prev_y, cow_width_px, cow_lines * char_h, 0x000000);
            for (int i = 0; i < cow_lines; i++) {
                int line_y = current_y + (i * char_h);
                for (int j = 0; cow[i][j] != '\0'; j++) {
                    vesa_draw_char(cow[i][j], x_start + (j * char_w), line_y, 0xFFFFFF, 0x000000);
                }
            }
            vesa_swap();
            busy_ms(ms_per_frame);
            prev_y = current_y;
        }
        for (int step = frames_per_jump; step >= 0; step--) {
            int current_y = top_y + ((bottom_y - top_y) * step / frames_per_jump);
            vesa_draw_rec(x_start, prev_y, cow_width_px, cow_lines * char_h, 0x000000);
            for (int i = 0; i < cow_lines; i++) {
                int line_y = current_y + (i * char_h);
                for (int j = 0; cow[i][j] != '\0'; j++) {
                    vesa_draw_char(cow[i][j], x_start + (j * char_w), line_y, 0xFFFFFF, 0x000000);
                }
            }
            vesa_swap();
            busy_ms(ms_per_frame);
            prev_y = current_y;
        }
    }
    vesa_clear(0x000000);
    vesa_swap();
}

void cmd_mem(int argc, char** argv) {
    (void)argc;
    (void)argv;
    uint32_t free_kb = pmm_count_mem();
    klogf("Free memory: %d KB (%d MB)\n", free_kb, free_kb / 1024);
}

static void cmd_ac97_stop(int argc, char** argv) {
    (void)argc;
    (void)argv;
    ac97_stop();
}

static void cmd_ac97_pause(int argc, char** argv) {
    (void)argc;
    (void)argv;
    ac97_pause();
}

void cmd_meow(int argc, char** argv) {
    (void)argc;
    (void)argv;
    const char *cat =
"    /\\___/\\   \n"
"   /       \\  \n"
"  |  u   u  | \n"
"--|----*----|--\n"
"   \\   w   /       \n"
"     ======\n"
"   /       \\ __   \n"
"   |        |\\ \\   \n"
"   |        |/ /     \n"
"   |  | |   | /   \n"
"   \\ ml lm /_/      \n";
    vesa_print_string(cat);
}

void cmd_ld(int argc, char** argv) {
    (void)argc;
    (void)argv;
    int count = vfs_drive_count();
    if (count <= 0) {
        kklog_color("No drives detected.", 0xFF0000);
        return;
    }
    int mounts = vfs_mount_count();
    for (int i = 0; i < count; i++) {
        int fs = vfs_detect(i);
        part_entry_t table[PART_MAX];
        int has_table = (part_table_read(i, table) == 0);
        int part_count = 0;
        if (has_table) {
            for (int p = 0; p < PART_MAX; p++) if (table[p].used) part_count++;
        }

        const char* whole_desc = (fs != VFS_FS_NONE) ? vfs_fs_name(fs)
                                : (part_count > 0) ? "partitioned"
                                : "no filesystem";
        klogf("d%d  %d MB  [%s]  %s\n", i, (int)vfs_drive_size_mb(i), vfs_drive_bus(i), whole_desc);

        for (int j = 0; j < mounts; j++) {
            vfs_mount_info_t info;
            if (vfs_mount_get(j, &info) != 0 || info.drive != i || info.part_lba != 0) continue;
            klogf("    mounted at %s%s\n", info.mountpoint, info.is_root ? " (root)" : "");
        }
        if (has_table && part_count > 0) {
            for (int p = 0; p < PART_MAX; p++) {
                if (!table[p].used) continue;
                int start_mb = (int)(table[p].start_lba / 2048);
                int size_mb = (int)(table[p].sector_count / 2048);
                klogf("  [%d] %s  start=%dMB  size=%dMB\n", p, part_type_name(table[p].type), start_mb, size_mb);
                for (int j = 0; j < mounts; j++) {
                    vfs_mount_info_t info;
                    if (vfs_mount_get(j, &info) != 0 || info.drive != i) continue;
                    if (info.part_lba != table[p].start_lba) continue;
                    klogf("      mounted at %s%s\n", info.mountpoint, info.is_root ? " (root)" : "");
                }
            }
        }
    }
}

static int is_fs_name(const char* s);
static void drive_label(int drive, char* out);

void cmd_partls(int argc, char** argv) {
    if (argc < 2) {
        kklog("Usage: partls <drive>");
        return;
    }
    int drive = vfs_parse_drive(argv[1]);
    if (drive < 0) {
        kklogf("partls: %s", vfs_strerror(VFS_E_NODRIVE));
        return;
    }
    part_entry_t table[PART_MAX];
    if (part_table_read(drive, table) != 0) {
        kklog("partls: could not read partition table");
        return;
    }
    int drive_mb = (int)vfs_drive_size_mb(drive);
    kklogf("Drive d%d - %d MB total", drive, drive_mb);
    int any = 0;
    for (int i = 0; i < PART_MAX; i++) {
        if (!table[i].used) continue;
        any = 1;
        int start_mb = (int)(table[i].start_lba / 2048);
        int size_mb = (int)(table[i].sector_count / 2048);
        kklogf("  [%d] %s  start=%dMB  size=%dMB", i, part_type_name(table[i].type), start_mb, size_mb);
    }
    if (!any) kklog("  (no partitions - use: partmk <drive> <index> <start_mb> <size_mb> <fat32|cos>)");
}

void cmd_partmk(int argc, char** argv) {
    if (argc < 6 || !is_fs_name(argv[5])) {
        kklog("Usage: partmk <drive> <index 0-3> <start_mb> <size_mb> <fat32|cos>");
        kklog("  e.g. a small 2GB CrusadIA slice starting right after a 256MB boot area:");
        kklog("       partmk d0 0 256 2048 cos");
        return;
    }
    int index = atoi(argv[2]);
    uint32_t start_mb = (uint32_t)atoi(argv[3]);
    uint32_t size_mb = (uint32_t)atoi(argv[4]);
    int r = vfs_part_create(argv[1], index, start_mb, size_mb, argv[5]);
    if (r != 0) kklogf("partmk: %s", vfs_strerror(r));
    else kklogf("Created partition %d on %s (%d MB at %d MB)", index, argv[1], (int)size_mb, (int)start_mb);
}

void cmd_partrm(int argc, char** argv) {
    if (argc < 3) {
        kklog("Usage: partrm <drive> <index 0-3>");
        return;
    }
    int index = atoi(argv[2]);
    int r = vfs_part_delete(argv[1], index);
    if (r != 0) kklogf("partrm: %s", vfs_strerror(r));
    else kklogf("Removed partition %d from %s (data left on disk, only the table entry was cleared)", index, argv[1]);
}

void cmd_partfmt(int argc, char** argv) {
    if (argc < 4 || !is_fs_name(argv[3])) {
        kklog("Usage: partfmt <drive> <index 0-3> <fat32|cos>");
        return;
    }
    int index = atoi(argv[2]);
    kklog_color("FORMATTING PARTITION...", 0xFFFF00);
    int r = vfs_format_part(argv[1], index, argv[3]);
    if (r != 0) kklogf("partfmt: %s", vfs_strerror(r));
    else kklogf("Partition %d on %s formatted", index, argv[1]);
}

void cmd_partuse(int argc, char** argv) {
    if (argc < 3) {
        kklog("Usage: partuse <drive> <index 0-3> [mountpoint]");
        return;
    }
    int drive = vfs_parse_drive(argv[1]);
    int index = atoi(argv[2]);
    char target[VFS_PATH_MAX];
    if (argc >= 4) {
        strcpy(target, argv[3]);
    } else {
        strcpy(target, "/mount/");
        char label[8];
        drive_label(drive < 0 ? 0 : drive, label);
        strcat(target, label);
        strcat(target, "p");
        char idxbuf[4];
        itoa(index, idxbuf, 10);
        strcat(target, idxbuf);
    }
    int r = vfs_mount_part(argv[1], index, target);
    if (r != 0) {
        kklogf("partuse: %s", vfs_strerror(r));
        return;
    }
    kklogf("Mounted %s partition %d at %s", argv[1], index, target);
    vfs_chdir(target);
}

void cmd_clear(int argc, char** argv) {
    vesa_clear(0x000000);
}

void cmd_reboot(int argc, char** argv) {
    kklog("reboot in process\n");
    reboot_triple_fault();

}

void cmd_time(int argc, char** argv) {
    int year, month, day;
    int hour, min, sec;
    rtc_get_datetime(&year, &month, &day, &hour, &min, &sec);
    char b[8];
    klog_color("RTC: ", 0x009000);
    itoa(year, b, 10); klog_color(b, 0x009000); itoa(month, b, 10); klog_color(" ", 0x009000); klog_color(b, 0x009000); itoa(day, b, 10); klog_color(" ", 0x009000); klog_color(b, 0x009000); klog_color(" ", 0x009000);
    itoa(hour, b, 10); klog_color(b, 0x009000); klog_color(":", 0x009000);
    itoa(min, b, 10); klog_color(b, 0x009000); klog_color(":", 0x009000);
    itoa(sec, b, 10); klog_color(b, 0x009000);
    klog_color("\n", 0x009000);
}

void cmd_shutdown(int argc, char** argv) {
    kklog_color("\nPREPARING FS...\n", 0xFF0000);
    vfs_shutdown();
    busy_ms(1000);
    uint32_t screen_width = Wwidth();
    uint32_t screen_height = Hheight();
    vesa_draw_rec(0, 0, screen_width, screen_height, 0x000000);
    const char* verse = "When you lie down, you will not be afraid. Yes, you will lie down, and your sleep will be sweet. (PROVERBS 3:24)";
    const char* msg = "IT IS NOW SAFE TO TURN OFF YOUR COMPUTER. GOOD NIGHT :)";
    int start_x_msg = ((int)screen_width - (int)(strlen(msg) * 8)) / 2;
    if (start_x_msg < 0) start_x_msg = 0;
    int start_y_msg = (int)screen_height / 2;
    int start_x_verse = ((int)screen_width - (int)(strlen(verse) * 8)) / 2;
    if (start_x_verse < 0) start_x_verse = 0;
    int start_y_verse = start_y_msg - 20;
    for (int i = 0; verse[i] != '\0'; i++) {
        vesa_draw_char(verse[i], start_x_verse + (i * 8), start_y_verse, 0x2BC7FB, 0x000000);
    }
    for (int i = 0; msg[i] != '\0'; i++) {
        vesa_draw_char(msg[i], start_x_msg + (i * 8), start_y_msg, 0x2BC7FB, 0x000000);
    }
    vesa_swap();
    for (;;) asm volatile ("pause");
}

#define FMT_MAX_MOUNTS 8

static int is_fs_name(const char* s) {
    return strcasecmp(s, "fat32") == 0 || strcasecmp(s, "fat") == 0 ||
           strcasecmp(s, "cos") == 0 || strcasecmp(s, "cosfs") == 0;
}

static int drive_mounts(int drive, char paths[][VFS_PATH_MAX], int max) {
    int found = 0;
    int count = vfs_mount_count();
    for (int i = 0; i < count && found < max; i++) {
        vfs_mount_info_t info;
        if (vfs_mount_get(i, &info) == 0 && info.drive == drive) {
            strcpy(paths[found], info.mountpoint);
            found++;
        }
    }
    return found;
}

static int root_mounted(void) {
    int count = vfs_mount_count();
    for (int i = 0; i < count; i++) {
        vfs_mount_info_t info;
        if (vfs_mount_get(i, &info) == 0 && info.is_root) return 1;
    }
    return 0;
}

static void drive_label(int drive, char* out) {
    out[0] = 'd';
    itoa(drive, out + 1, 10);
}

static int format_drive(const char* input, const char* fsname) {
    int drive = vfs_parse_drive(input);
    if (drive < 0) return VFS_E_NODRIVE;
    char label[8];
    drive_label(drive, label);
    char paths[FMT_MAX_MOUNTS][VFS_PATH_MAX];
    int n = drive_mounts(drive, paths, FMT_MAX_MOUNTS);
    int r = 0;
    for (int i = n - 1; i >= 0 && r == 0; i--) {
        if (strcmp(paths[i], "/") == 0) continue;
        r = vfs_umount(paths[i]);
    }
    for (int i = 0; i < n && r == 0; i++) {
        if (strcmp(paths[i], "/") != 0) continue;
        r = vfs_umount("/");
    }
    if (r == 0) r = vfs_format(label, fsname);
    if (n == 0 && r == 0) {
        strcpy(paths[0], root_mounted() ? "/mount/" : "/");
        if (paths[0][1] != '\0') strcat(paths[0], label);
        n = 1;
    }
    for (int i = 0; i < n; i++) {
        if (strcmp(paths[i], "/") != 0) continue;
        int rr = vfs_mount(label, "/");
        if (r == 0 && rr != 0) r = rr;
    }
    for (int i = 0; i < n; i++) {
        if (strcmp(paths[i], "/") == 0) continue;
        int rr = vfs_mount(label, paths[i]);
        if (r == 0 && rr != 0) r = rr;
    }
    return r;
}

static void read_file(const char* path) {
    int fd = r3_open(path, O_RDONLY);
    if (fd < 0) {
        kklogf("read: %s", vfs_strerror(fd));
        return;
    }
    static uint8_t buf[32768];
    long size = r3_lseek(fd, 0, SEEK_END);
    r3_lseek(fd, 0, SEEK_SET);
    uint32_t count = size > (long)sizeof(buf) ? sizeof(buf) : (size > 0 ? (uint32_t)size : 0);
    long bytes = count ? r3_read(fd, buf, count) : 0;
    r3_close(fd);
    if (bytes <= 0) {
        kklog("Error: Could not read file (or file is empty)");
        return;
    }
    for (long i = 0; i < bytes && buf[i] != '\0'; i++) {
        char ch[2] = {(char)buf[i], '\0'};
        vesa_print_string(ch);
    }
    vesa_print_string("\n");
}

void cmd_setroot(int argc, char **argv) {
    if (argc < 2) {
        kklog("Usage: setroot <drive>");
        return;
    }
    int r = vfs_mount(argv[1], "/");
    if (r != 0) {
        kklogf("setroot: %s", vfs_strerror(r));
    } else {
        kklogf("Root set to %s", argv[1]);
    }
}

void cmd_mount(int argc, char** argv) {
    if (argc < 3) {
        kklog("Usage: mount <drive> <location>");
        return;
    }
    int r = vfs_mount(argv[1], argv[2]);
    if (r != 0) {
        kklogf("mount: %s", vfs_strerror(r));
        return;
    }
    kklogf("Mounted %s at %s", argv[1], argv[2]);
}

void cmd_umount(int argc, char** argv) {
    if (argc < 2) {
        kklog("Usage: umount <drive|location>");
        return;
    }
    int r = vfs_umount(argv[1]);
    if (r != 0) kklogf("umount: %s", vfs_strerror(r));
    else kklogf("Unmounted %s", argv[1]);
}

void cmd_usedisk(int argc, char** argv) {
    if (argc < 2) {
        kklog("Usage: use <drive>");
        return;
    }
    int drive = vfs_parse_drive(argv[1]);
    if (drive < 0) {
        kklogf("use: %s", vfs_strerror(VFS_E_NODRIVE));
        return;
    }
    char label[8];
    drive_label(drive, label);
    char paths[1][VFS_PATH_MAX];
    int r = 0;
    if (drive_mounts(drive, paths, 1) == 0) {
        strcpy(paths[0], "/mount/");
        strcat(paths[0], label);
        r = vfs_mount(label, paths[0]);
    }
    if (r == 0) r = vfs_chdir(paths[0]);
    if (r != 0) kklogf("use: %s", vfs_strerror(r));
}

void cmd_find(int argc, char** argv) {
    if (argc < 2) {
        kklogf("usage: find <tag>\n");
        return;
    }
    uint32_t results[32];
    int found_count = vfs_find_by_tag(argv[1], results, 32);
    if (found_count < 0) {
        kklogf("find: %s", vfs_strerror(found_count));
        return;
    }
    if (found_count == 0) kklogf("No files found with tag: %s", argv[1]);
    else {
        kklogf("Found %d files:", found_count);
        for (int i = 0; i < found_count; i++) kklogf(" - Inode: %d", results[i]);
    }
    klog("\n");
}

void cmd_app(int argc, char** argv) {
    if (argc < 2) {
        kklog("Usage: app <app_name> <flag (optional)>");
        return;
    }
    app(argv[1], argc > 2 ? argv[2] : "");
}

void cmd_fs(int argc, char** argv) {
    (void)argc;
    (void)argv;
    int count = vfs_mount_count();
    for (int i = 0; i < count; i++) {
        vfs_mount_info_t info;
        if (vfs_mount_get(i, &info) == 0)
            klogf("%s at %s on d%d%s\n", vfs_fs_name(info.fs), info.mountpoint, info.drive, info.is_root ? " [root]" : "");
    }
    if (!count) kklog("No filesystems are mounted.");
}

void cmd_format(int argc, char** argv) {
    const char* drive = 0;
    const char* fsname = 0;
    for (int i = 1; i < argc; i++) {
        if (is_fs_name(argv[i])) fsname = argv[i];
        else drive = argv[i];
    }
    if (!drive || !fsname) {
        kklog("Usage: format <drive> <fat32|cos>");
        return;
    }
    kklog_color("FORMATTING...", 0xFFFF00);
    int r = format_drive(drive, fsname);
    if (r != 0) kklogf("format: %s", vfs_strerror(r));
    else kklogf("%s formatted", drive);
}

static int path_join(char* out, int outsz, const char* dir, const char* name);

static const char* base_name(const char* path) {
    const char* s = strrchr(path, '/');
    return s ? s + 1 : path;
}

static int path_is_dir(const char* path) {
    vfs_stat_t st;
    if (vfs_stat(path, &st) != 0) return 0;
    return st.is_dir;
}

static void do_ls(const char* path, int longfmt, int onecol, int recursive, int header) {
    vfs_dirent_t entries[64];
    int count = vfs_readdir(path, entries, 64);
    if (count < 0) {
        kklogf("ls: cannot access '%s': %s\n", path, vfs_strerror(count));
        return;
    }
    if (header) klogf("%s:\n", path);
    int col = 0;
    for (int i = 0; i < count; i++) {
        if (longfmt) {
            klogf("%c %8d ", entries[i].is_dir ? 'd' : '-', entries[i].size);
            klog_color(entries[i].name, entries[i].is_dir ? 0xFF0000 : 0x00FF00);
            klog("\n");
        } else if (onecol) {
            klog_color(entries[i].name, entries[i].is_dir ? 0xFF0000 : 0x00FF00);
            klog("\n");
        } else {
            klog("  ");
            klog_color(entries[i].name, entries[i].is_dir ? 0xFF0000 : 0x00FF00);
            if (++col % 4 == 0) klog("\n");
        }
    }
    if (!longfmt && !onecol && count && col % 4 != 0) klog("\n");
    if (recursive) {
        for (int i = 0; i < count; i++) {
            if (!entries[i].is_dir) continue;
            if (strcmp(entries[i].name, ".") == 0 || strcmp(entries[i].name, "..") == 0) continue;
            char child[VFS_PATH_MAX];
            path_join(child, sizeof(child), path, entries[i].name);
            klog("\n");
            do_ls(child, longfmt, onecol, recursive, 1);
        }
    }
}

void cmd_ls(int argc, char** argv) {
    int longfmt = 0, onecol = 0, recursive = 0, all = 0;
    const char* paths[16];
    int npaths = 0;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1] != '\0') {
            for (int j = 1; argv[i][j]; j++) {
                if (argv[i][j] == 'l') longfmt = 1;
                else if (argv[i][j] == '1') onecol = 1;
                else if (argv[i][j] == 'R') recursive = 1;
                else if (argv[i][j] == 'a') all = 1;
            }
        } else if (npaths < 16) {
            paths[npaths++] = argv[i];
        }
    }
    (void)all;
    if (npaths == 0) paths[npaths++] = ".";
    for (int i = 0; i < npaths; i++) {
        do_ls(paths[i], longfmt, onecol, recursive, npaths > 1 || recursive);
        if (i + 1 < npaths) klog("\n");
    }
}

void cmd_cd(int argc, char** argv) {
    if (argc < 2) {
        kklogf("%s", vfs_getcwd());
        return;
    }
    int r = vfs_chdir(argv[1]);
    if (r != 0) kklogf("cd: %s", vfs_strerror(r));
}

void cmd_pwd(int argc, char** argv) {
    (void)argc;
    (void)argv;
    kklogf("%s\n", vfs_getcwd());
}

static int path_join(char* out, int outsz, const char* dir, const char* name) {
    int n = 0;
    for (int i = 0; dir[i] && n < outsz - 1; i++) out[n++] = dir[i];
    if (n > 0 && out[n - 1] != '/' && n < outsz - 1) out[n++] = '/';
    for (int i = 0; name[i] && n < outsz - 1; i++) out[n++] = name[i];
    out[n] = '\0';
    return n;
}

static void mkdir_one(const char* path, int parents) {
    if (!parents) {
        int r = r3_mkdir(path);
        if (r != 0) kklogf("mkdir: cannot create directory '%s'\n", path);
        return;
    }
    char buf[VFS_PATH_MAX];
    int len = 0;
    for (int i = 0; path[i] && len < VFS_PATH_MAX - 1; i++) {
        buf[len++] = path[i];
        buf[len] = '\0';
        if (path[i] == '/' && len > 1) r3_mkdir(buf);
    }
    r3_mkdir(buf);
}

void cmd_mkdir(int argc, char** argv) {
    int parents = 0;
    int npaths = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-p") == 0) parents = 1;
        else npaths++;
    }
    if (!npaths) {
        kklog("Usage: mkdir [-p] <dir>...\n");
        return;
    }
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-p") == 0) continue;
        mkdir_one(argv[i], parents);
    }
}

static int remove_recursive(const char* path) {
    if (!path_is_dir(path)) return r3_unlink(path);
    vfs_dirent_t entries[64];
    int count = vfs_readdir(path, entries, 64);
    if (count < 0) return count;
    for (int i = 0; i < count; i++) {
        if (strcmp(entries[i].name, ".") == 0 || strcmp(entries[i].name, "..") == 0) continue;
        char child[VFS_PATH_MAX];
        path_join(child, sizeof(child), path, entries[i].name);
        remove_recursive(child);
    }
    return vfs_remove(path);
}

void cmd_rm(int argc, char** argv) {
    int recursive = 0, force = 0;
    const char* paths[16];
    int npaths = 0;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1] != '\0') {
            for (int j = 1; argv[i][j]; j++) {
                if (argv[i][j] == 'r' || argv[i][j] == 'R') recursive = 1;
                else if (argv[i][j] == 'f') force = 1;
            }
        } else if (npaths < 16) {
            paths[npaths++] = argv[i];
        }
    }
    if (!npaths) {
        kklog("Usage: rm [-rf] <path>...\n");
        return;
    }
    for (int i = 0; i < npaths; i++) {
        if (recursive && path_is_dir(paths[i])) {
            int r = remove_recursive(paths[i]);
            if (r != 0 && !force) kklogf("rm: cannot remove '%s'\n", paths[i]);
        } else if (path_is_dir(paths[i])) {
            if (!force) kklogf("rm: cannot remove '%s': is a directory\n", paths[i]);
        } else {
            int r = r3_unlink(paths[i]);
            if (r != 0 && !force) kklogf("rm: cannot remove '%s'\n", paths[i]);
        }
    }
}

static int copy_file(const char* src, const char* dst) {
    int sfd = r3_open(src, O_RDONLY);
    if (sfd < 0) return -1;
    int dfd = r3_open(dst, O_WRONLY | O_CREAT | O_TRUNC);
    if (dfd < 0) {
        r3_close(sfd);
        return -1;
    }
    static uint8_t buf[4096];
    long n;
    while ((n = r3_read(sfd, buf, sizeof(buf))) > 0) {
        r3_write(dfd, buf, (uint32_t)n);
    }
    r3_close(sfd);
    r3_close(dfd);
    return 0;
}

static int copy_recursive(const char* src, const char* dst) {
    if (!path_is_dir(src)) return copy_file(src, dst);
    r3_mkdir(dst);
    vfs_dirent_t entries[64];
    int count = vfs_readdir(src, entries, 64);
    if (count < 0) return count;
    for (int i = 0; i < count; i++) {
        if (strcmp(entries[i].name, ".") == 0 || strcmp(entries[i].name, "..") == 0) continue;
        char childsrc[VFS_PATH_MAX];
        char childdst[VFS_PATH_MAX];
        path_join(childsrc, sizeof(childsrc), src, entries[i].name);
        path_join(childdst, sizeof(childdst), dst, entries[i].name);
        copy_recursive(childsrc, childdst);
    }
    return 0;
}

void cmd_cp(int argc, char** argv) {
    int recursive = 0;
    const char* paths[16];
    int npaths = 0;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1] != '\0') {
            for (int j = 1; argv[i][j]; j++) {
                if (argv[i][j] == 'r' || argv[i][j] == 'R') recursive = 1;
            }
        } else if (npaths < 16) {
            paths[npaths++] = argv[i];
        }
    }
    if (npaths < 2) {
        kklog("Usage: cp [-r] <src>... <dst>\n");
        return;
    }
    const char* dst = paths[npaths - 1];
    int nsrc = npaths - 1;
    int dst_is_dir = path_is_dir(dst);
    if (nsrc > 1 && !dst_is_dir) {
        kklogf("cp: target '%s' is not a directory\n", dst);
        return;
    }
    for (int i = 0; i < nsrc; i++) {
        char target[VFS_PATH_MAX];
        const char* real_dst = dst;
        if (dst_is_dir) {
            path_join(target, sizeof(target), dst, base_name(paths[i]));
            real_dst = target;
        }
        int r;
        if (recursive && path_is_dir(paths[i])) r = copy_recursive(paths[i], real_dst);
        else if (path_is_dir(paths[i])) {
            kklogf("cp: -r not specified; omitting directory '%s'\n", paths[i]);
            continue;
        } else r = copy_file(paths[i], real_dst);
        if (r != 0) kklogf("cp: cannot copy '%s'\n", paths[i]);
    }
}

void cmd_mv(int argc, char** argv) {
    const char* paths[16];
    int npaths = 0;
    for (int i = 1; i < argc; i++) {
        if (npaths < 16) paths[npaths++] = argv[i];
    }
    if (npaths < 2) {
        kklog("Usage: mv <src>... <dst>\n");
        return;
    }
    const char* dst = paths[npaths - 1];
    int nsrc = npaths - 1;
    int dst_is_dir = path_is_dir(dst);
    if (nsrc > 1 && !dst_is_dir) {
        kklogf("mv: target '%s' is not a directory\n", dst);
        return;
    }
    for (int i = 0; i < nsrc; i++) {
        char target[VFS_PATH_MAX];
        const char* real_dst = dst;
        if (dst_is_dir) {
            path_join(target, sizeof(target), dst, base_name(paths[i]));
            real_dst = target;
        }
        int r = path_is_dir(paths[i]) ? copy_recursive(paths[i], real_dst) : copy_file(paths[i], real_dst);
        if (r != 0) {
            kklogf("mv: cannot move '%s'\n", paths[i]);
            continue;
        }
        if (path_is_dir(paths[i])) remove_recursive(paths[i]);
        else r3_unlink(paths[i]);
    }
}

void cmd_touch(int argc, char** argv) {
    if (argc < 2) {
        kklog("Usage: touch <file>...\n");
        return;
    }
    for (int i = 1; i < argc; i++) {
        int fd = r3_open(argv[i], O_WRONLY | O_CREAT);
        if (fd < 0) {
            kklogf("touch: cannot touch '%s'\n", argv[i]);
            continue;
        }
        r3_close(fd);
    }
}

void cmd_cat(int argc, char** argv) {
    int numbered = 0;
    const char* paths[16];
    int npaths = 0;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1] != '\0') {
            for (int j = 1; argv[i][j]; j++) {
                if (argv[i][j] == 'n') numbered = 1;
            }
        } else if (npaths < 16) {
            paths[npaths++] = argv[i];
        }
    }
    if (!npaths) {
        kklog("Usage: cat [-n] <file>...\n");
        return;
    }
    static uint8_t buf[4096];
    for (int p = 0; p < npaths; p++) {
        int fd = r3_open(paths[p], O_RDONLY);
        if (fd < 0) {
            kklogf("cat: %s: cannot open\n", paths[p]);
            continue;
        }
        long n;
        int at_line_start = 1;
        int line = 1;
        while ((n = r3_read(fd, buf, sizeof(buf))) > 0) {
            for (long k = 0; k < n; k++) {
                if (numbered && at_line_start) {
                    klogf("%6d\t", line++);
                    at_line_start = 0;
                }
                char ch[2] = {(char)buf[k], '\0'};
                vesa_print_string(ch);
                if (buf[k] == '\n') at_line_start = 1;
            }
        }
        r3_close(fd);
    }
}

#define TEXT_BUF_SIZE 32768
#define TEXT_MAX_LINES 512

static uint8_t text_buf[TEXT_BUF_SIZE];
static char* text_lines[TEXT_MAX_LINES];

static long load_file(const char* path, uint8_t* buf, long bufsz) {
    int fd = r3_open(path, O_RDONLY);
    if (fd < 0) return -1;
    long size = r3_lseek(fd, 0, SEEK_END);
    r3_lseek(fd, 0, SEEK_SET);
    uint32_t count = size > bufsz ? (uint32_t)bufsz : (size > 0 ? (uint32_t)size : 0);
    long bytes = count ? r3_read(fd, buf, count) : 0;
    r3_close(fd);
    return bytes;
}

static int split_lines(uint8_t* buf, long bytes, char** lines, int maxlines) {
    int n = 0;
    long start = 0;
    for (long i = 0; i < bytes; i++) {
        if (buf[i] == '\n') {
            buf[i] = '\0';
            if (n < maxlines) lines[n++] = (char*)(buf + start);
            start = i + 1;
        }
    }
    if (start < bytes && n < maxlines) lines[n++] = (char*)(buf + start);
    return n;
}

void cmd_echo(int argc, char** argv) {
    int nonewline = 0, interpret = 0;
    int start = 1;
    for (; start < argc; start++) {
        if (strcmp(argv[start], "-n") == 0) nonewline = 1;
        else if (strcmp(argv[start], "-e") == 0) interpret = 1;
        else break;
    }
    for (int i = start; i < argc; i++) {
        const char* s = argv[i];
        if (interpret) {
            for (int j = 0; s[j]; j++) {
                if (s[j] == '\\' && s[j + 1] == 'n') {
                    klog("\n");
                    j++;
                } else if (s[j] == '\\' && s[j + 1] == 't') {
                    klog("\t");
                    j++;
                } else {
                    char ch[2] = {s[j], '\0'};
                    klog(ch);
                }
            }
        } else {
            klog(s);
        }
        if (i + 1 < argc) klog(" ");
    }
    if (!nonewline) klog("\n");
}

void cmd_printf(int argc, char** argv) {
    if (argc < 2) {
        kklog("Usage: printf <format> [args...]\n");
        return;
    }
    const char* fmt = argv[1];
    int argi = 2;
    for (int i = 0; fmt[i]; i++) {
        if (fmt[i] == '\\' && fmt[i + 1] == 'n') {
            klog("\n");
            i++;
        } else if (fmt[i] == '\\' && fmt[i + 1] == 't') {
            klog("\t");
            i++;
        } else if (fmt[i] == '%' && fmt[i + 1] == 's') {
            klog(argi < argc ? argv[argi++] : "");
            i++;
        } else if (fmt[i] == '%' && fmt[i + 1] == 'd') {
            int v = argi < argc ? atoi(argv[argi++]) : 0;
            char b[12];
            itoa(v, b, 10);
            klog(b);
            i++;
        } else if (fmt[i] == '%' && fmt[i + 1] == '%') {
            klog("%");
            i++;
        } else {
            char ch[2] = {fmt[i], '\0'};
            klog(ch);
        }
    }
}

void cmd_head(int argc, char** argv) {
    int n = 10;
    const char* path = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) n = atoi(argv[++i]);
        else path = argv[i];
    }
    if (!path) {
        kklog("Usage: head [-n N] <file>\n");
        return;
    }
    long bytes = load_file(path, text_buf, TEXT_BUF_SIZE);
    if (bytes < 0) {
        kklogf("head: cannot open '%s'\n", path);
        return;
    }
    int count = split_lines(text_buf, bytes, text_lines, TEXT_MAX_LINES);
    int limit = n < count ? n : count;
    for (int i = 0; i < limit; i++) klogf("%s\n", text_lines[i]);
}

void cmd_tail(int argc, char** argv) {
    int n = 10;
    const char* path = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) n = atoi(argv[++i]);
        else path = argv[i];
    }
    if (!path) {
        kklog("Usage: tail [-n N] <file>\n");
        return;
    }
    long bytes = load_file(path, text_buf, TEXT_BUF_SIZE);
    if (bytes < 0) {
        kklogf("tail: cannot open '%s'\n", path);
        return;
    }
    int count = split_lines(text_buf, bytes, text_lines, TEXT_MAX_LINES);
    int from = count - n;
    if (from < 0) from = 0;
    for (int i = from; i < count; i++) klogf("%s\n", text_lines[i]);
}

void cmd_wc(int argc, char** argv) {
    int show_l = 0, show_w = 0, show_c = 0;
    const char* path = 0;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1] != '\0') {
            for (int j = 1; argv[i][j]; j++) {
                if (argv[i][j] == 'l') show_l = 1;
                else if (argv[i][j] == 'w') show_w = 1;
                else if (argv[i][j] == 'c') show_c = 1;
            }
        } else path = argv[i];
    }
    if (!path) {
        kklog("Usage: wc [-lwc] <file>\n");
        return;
    }
    if (!show_l && !show_w && !show_c) show_l = show_w = show_c = 1;
    long bytes = load_file(path, text_buf, TEXT_BUF_SIZE);
    if (bytes < 0) {
        kklogf("wc: cannot open '%s'\n", path);
        return;
    }
    long lines = 0, words = 0;
    int inword = 0;
    for (long i = 0; i < bytes; i++) {
        if (text_buf[i] == '\n') lines++;
        if (text_buf[i] == ' ' || text_buf[i] == '\t' || text_buf[i] == '\n') {
            inword = 0;
        } else {
            if (!inword) words++;
            inword = 1;
        }
    }
    if (show_l) klogf("%d ", (int)lines);
    if (show_w) klogf("%d ", (int)words);
    if (show_c) klogf("%d ", (int)bytes);
    klogf("%s\n", path);
}

void cmd_grep(int argc, char** argv) {
    int shownum = 0, invert = 0;
    const char* pattern = 0;
    const char* path = 0;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1] != '\0') {
            for (int j = 1; argv[i][j]; j++) {
                if (argv[i][j] == 'n') shownum = 1;
                else if (argv[i][j] == 'v') invert = 1;
            }
        } else if (!pattern) {
            pattern = argv[i];
        } else {
            path = argv[i];
        }
    }
    if (!pattern || !path) {
        kklog("Usage: grep [-nv] <pattern> <file>\n");
        return;
    }
    long bytes = load_file(path, text_buf, TEXT_BUF_SIZE);
    if (bytes < 0) {
        kklogf("grep: cannot open '%s'\n", path);
        return;
    }
    int count = split_lines(text_buf, bytes, text_lines, TEXT_MAX_LINES);
    for (int i = 0; i < count; i++) {
        int match = strstr(text_lines[i], pattern) != 0;
        if (match != invert) {
            if (shownum) klogf("%d:", i + 1);
            klogf("%s\n", text_lines[i]);
        }
    }
}

static int cmp_lines(const void* a, const void* b) {
    return strcmp(*(const char**)a, *(const char**)b);
}

void cmd_sort(int argc, char** argv) {
    int reverse = 0;
    const char* path = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-r") == 0) reverse = 1;
        else path = argv[i];
    }
    if (!path) {
        kklog("Usage: sort [-r] <file>\n");
        return;
    }
    long bytes = load_file(path, text_buf, TEXT_BUF_SIZE);
    if (bytes < 0) {
        kklogf("sort: cannot open '%s'\n", path);
        return;
    }
    int count = split_lines(text_buf, bytes, text_lines, TEXT_MAX_LINES);
    qsort(text_lines, count, sizeof(char*), cmp_lines);
    if (!reverse) {
        for (int i = 0; i < count; i++) klogf("%s\n", text_lines[i]);
    } else {
        for (int i = count - 1; i >= 0; i--) klogf("%s\n", text_lines[i]);
    }
}

void cmd_uniq(int argc, char** argv) {
    if (argc < 2) {
        kklog("Usage: uniq <file>\n");
        return;
    }
    long bytes = load_file(argv[1], text_buf, TEXT_BUF_SIZE);
    if (bytes < 0) {
        kklogf("uniq: cannot open '%s'\n", argv[1]);
        return;
    }
    int count = split_lines(text_buf, bytes, text_lines, TEXT_MAX_LINES);
    for (int i = 0; i < count; i++) {
        if (i == 0 || strcmp(text_lines[i], text_lines[i - 1]) != 0) klogf("%s\n", text_lines[i]);
    }
}

void cmd_true(int argc, char** argv) {
    (void)argc;
    (void)argv;
}

void cmd_false(int argc, char** argv) {
    (void)argc;
    (void)argv;
}

void cmd_whoami(int argc, char** argv) {
    (void)argc;
    (void)argv;
    kklog("root\n");
}

void cmd_uname(int argc, char** argv) {
    (void)argc;
    (void)argv;
    kklog("Crusader OS i686\n");
}

void cmd_basename(int argc, char** argv) {
    if (argc < 2) {
        kklog("Usage: basename <path>\n");
        return;
    }
    kklogf("%s\n", base_name(argv[1]));
}

void cmd_dirname(int argc, char** argv) {
    if (argc < 2) {
        kklog("Usage: dirname <path>\n");
        return;
    }
    char buf[VFS_PATH_MAX];
    strncpy(buf, argv[1], sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    char* slash = strrchr(buf, '/');
    if (!slash) {
        kklog(".\n");
        return;
    }
    if (slash == buf) {
        kklog("/\n");
        return;
    }
    *slash = '\0';
    kklogf("%s\n", buf);
}

void cmd_which(int argc, char** argv) {
    if (argc < 2) {
        kklog("Usage: which <command>\n");
        return;
    }
    for (int i = 0; i < command_count; i++) {
        if (strcmp(commands[i].name, argv[1]) == 0) {
            kklogf("%s\n", argv[1]);
            return;
        }
    }
    kklogf("which: %s: not found\n", argv[1]);
}

void cmd_read(int argc, char** argv) {
    if (argc < 2) {
        kklog("Usage: read <filename>");
        return;
    }
    read_file(argv[1]);
}

void cmd_wr(int argc, char** argv) {
    if (argc < 3) {
        kklog("Usage: wr <filename> <data>");
        return;
    }
    int fd = r3_open(argv[1], O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) {
        kklogf("write: %s", vfs_strerror(fd));
        return;
    }
    long len = (long)strlen(argv[2]);
    long r = len ? r3_write(fd, argv[2], (uint32_t)len) : 0;
    r3_close(fd);
    if (r < 0) kklogf("write: %s", vfs_strerror((int)r));
    else kklog("write successful");
}

void cmd_dl(int argc, char** argv) {
    if (argc < 2) {
        kklog("Usage: dl <file>");
        return;
    }
    if (r3_unlink(argv[1]) != 0) kklog("dl: file not found or path is a directory");
    else kklog("file deleted");
}

void cmd_mf(int argc, char** argv) {
    if (argc < 2) {
        kklog("Usage: mf <name>");
        return;
    }
    int r = r3_mkdir(argv[1]);
    if (r != 0) kklog("mkdir: failed");
    else kklog("directory created");
}

void cmd_usb(int argc, char** argv) {
    int count = usb_device_count();
    if (count == 0) {
        kklog_color("No USB devices connected.", 0xFF0000);
        return;
    }
    klogf_color("Connected USB devices: %d\n", 0x00FF00, count);
    for (int i = 0; i < count; i++) {
        usb_device_t* dev = usb_get_device(i);
        if (!dev) continue;
        klog("\n");
        klogf_color("Device %d\n", 0xFFFF00, i);
        klogf("  Address:      %d\n", dev->address);
        klogf("  Speed:        %s\n", usb_speed_str(dev->speed));
        klogf("  Vendor ID:    0x%x\n", dev->dev_desc.idVendor);
        klogf("  Product ID:   0x%x\n", dev->dev_desc.idProduct);
        klogf("  USB Version:  0x%x\n", dev->dev_desc.bcdUSB);
        klogf("  Class:        %s (0x%x)\n", usb_class_str(dev->iface_class), dev->iface_class);
        klogf("  Subclass:     0x%x\n", dev->iface_subclass);
        klogf("  Protocol:     0x%x\n", dev->iface_protocol);
        if (dev->hub_addr == 0) {
            klogf("  Attached to:  root hub, port %d\n", dev->hub_port + 1);
        } else {
            klogf("  Attached to:  hub @addr %d, port %d\n", dev->hub_addr, dev->hub_port + 1);
        }
        if (dev->ep_in_addr != 0) {
            klogf("  IN Endpoint:  0x%x (maxpkt %d, interval %d)\n", dev->ep_in_addr, dev->ep_in_maxpkt, dev->ep_in_interval);
        }
    }
}

#define BMP_MAX_ROW_BYTES 8192

static int bmp_parse_header(uint8_t* hdr, uint32_t* data_off, int32_t* width, int32_t* height, uint16_t* bpp, uint32_t* comp) {
    if (hdr[0] != 'B' || hdr[1] != 'M') return -1;
    memcpy(data_off, hdr + 10, 4);
    memcpy(width, hdr + 18, 4);
    memcpy(height, hdr + 22, 4);
    memcpy(bpp, hdr + 28, 2);
    memcpy(comp, hdr + 30, 4);
    if (*bpp != 24 || *comp != 0) return -2;
    return 0;
}

static void showimage_file(const char* path) {
    int fd = r3_open(path, O_RDONLY);
    if (fd < 0) {
        kklogf("showimage: %s", vfs_strerror(fd));
        return;
    }
    uint8_t hdr[54];
    r3_lseek(fd, 0, SEEK_SET);
    if (r3_read(fd, hdr, sizeof(hdr)) < (long)sizeof(hdr)) {
        r3_close(fd);
        klog_status("ERROR COULD NOT READ BMP HEADER", 0xFF0000);
        return;
    }
    uint32_t data_off, comp;
    int32_t width, height;
    uint16_t bpp;
    int rc = bmp_parse_header(hdr, &data_off, &width, &height, &bpp, &comp);
    if (rc == -1) {
        r3_close(fd);
        klog_status("NOT A VALID BMP FILE", 0xFF0000);
        return;
    } else if (rc == -2) {
        r3_close(fd);
        klog_status("UNSUPPORTED BMP FORMAT", 0xFF0000);
        return;
    }
    if (width <= 0 || height == 0) {
        r3_close(fd);
        klog_status("INVALID BMP DIMENSIONS", 0xFF0000);
        return;
    }
    int top_down = height < 0;
    uint32_t abs_height = top_down ? (uint32_t)(-height) : (uint32_t)height;
    uint32_t row_size = ((uint32_t)width * 3 + 3) & ~3u;
    static uint8_t row[BMP_MAX_ROW_BYTES];
    if (row_size > sizeof(row)) {
        r3_close(fd);
        klog_status("BMP TOO WIDE", 0xFF0000);
        return;
    }
    int origin_x = c_x;
    int origin_y = c_y;
    for (uint32_t r = 0; r < abs_height; r++) {
        uint32_t file_row = top_down ? r : (abs_height - 1 - r);
        uint32_t offset = data_off + file_row * row_size;
        r3_lseek(fd, offset, SEEK_SET);
        if (r3_read(fd, row, row_size) < (long)row_size) break;
        for (int32_t x = 0; x < width; x++) {
            uint8_t b = row[x * 3];
            uint8_t g = row[x * 3 + 1];
            uint8_t rr = row[x * 3 + 2];
            uint32_t color = ((uint32_t)rr << 16) | ((uint32_t)g << 8) | b;
            vesa_putpixel(origin_x + x, origin_y + (int)r, color);
        }
    }
    vesa_swap();
    r3_close(fd);
}

void cmd_showimage(int argc, char** argv) {
    if (argc < 2) {
        kklog("Usage: showimage <filename>");
        return;
    }
    showimage_file(argv[1]);
}

void cmd_open(int argc, char** argv) {
    if (argc < 2) {
        kklogf("usage: open <file>\n");
        return;
    }
    char* filename = argv[1];
    char* dot = strrchr(filename, '.');
    if (dot != NULL) {
        if (strcmp(dot, ".wav") == 0) {
            play_wav_file_jmp(filename);
        }
        else if (strcmp(dot, ".txt") == 0) {
            cmd_read(argc, argv);
        }

        else if (strcmp(dot, ".bmp") == 0) {
            cmd_showimage(argc, argv);
        }
        else if (strcmp(dot, ".elf") == 0) {
            cmd_exec(argc, argv);
        }
        else if (strcmp(dot, ".db") == 0 || strcmp(dot, ".sqlite") == 0 ||
                 strcmp(dot, ".sqlite3") == 0) {
            cmd_sqlite(argc, argv);
        }
        else {
            klog_status("UNKNOWN EXTENSION", 0xFF0000);
        }
    } else {
        klog_status("NO EXTENSION", 0xFF0000);
    }
}

void cmd_exec(int argc, char** argv) {
    if (argc < 2) {
        kklogf("usage: exec <file.elf>\n");
        return;
    }
    int r = elf_exec_argv(argv[1], &argv[1], argc - 1, 1);
    if (r != ELF_OK) {
        klogf_color("exec: %s: %s\n", 0xFF0000, argv[1], elf_strerror(r));
    }
}

void cmd_sqlite(int argc, char** argv) {
    int r = elf_exec_argv("/sqlite.elf", argv, argc, 1);
    if (r != ELF_OK) {
        klogf_color("sqlite: %s\n", 0xFF0000, elf_strerror(r));
    }
}

void cmd_export(int argc, char** argv) {
    if (argc < 2) {
        kklogf("usage: export KEY=VALUE\n");
        return;
    }
    char* eq = strchr(argv[1], '=');
    if (!eq) {
        kklogf("usage: export KEY=VALUE\n");
        return;
    }
    *eq = 0;
    if (env_set(argv[1], eq + 1) != 0) {
        klogf_color("export: failed to set %s\n", 0xFF0000, argv[1]);
    }
    *eq = '=';
}

void cmd_unset(int argc, char** argv) {
    if (argc < 2) {
        kklogf("usage: unset KEY\n");
        return;
    }
    env_unset(argv[1]);
}

void cmd_printenv(int argc, char** argv) {
    (void)argc;
    (void)argv;
    int n = env_count();
    for (int i = 0; i < n; i++) {
        kklogf("%s\n", env_entry(i));
    }
}

void cmd_ac97_set_volume(int argc, char** argv) {
    if (argc < 2) {
        kklog("Usage: vol <0-31>\n");
        return;
    }
    int val = atoi(argv[1]);
    if (val < 0) val = 0;
    if (val > 31) val = 31;
    uint8_t vol = (uint8_t)val;
    ac97_set_volume(vol);
}
uint8_t timezone = 0;

void cmd_set_timezone(int argc, char** argv) {
    if (argc < 2) {
        kklog("Usage: sett <0-12>\n");
        return;
    }
    int val = atoi(argv[1]);
    timezone = (uint8_t)val;
}

void cmd_send_serial(int argc, char** argv) {
    if (argc < 2) {
        kklog("Usage: ss <string>\n");
        return;
    }
    for (char *p = argv[1]; *p; p++) {
        write_serial(*p);
    }
}

static void pump_report(const char* label, int r, const char* reply) {
    if (r < 0) {
        klog_status("PUMP: NO REPLY (check adapter / serial enable link)", 0xFF0000);
        return;
    }
    kklogf("%s -> %s\n", label, reply);
}

void cmd_pumpon(int argc, char** argv) {
    (void)argc; (void)argv;
    if (!pump_is_ready()) { klog_status("PUMP: NO USB-SERIAL ADAPTER ATTACHED", 0xFF0000); return; }
    char reply[PUMP_MAX_MSG];
    int r = pump_start(reply, sizeof(reply));
    pump_report("start", r, reply);
}

void cmd_pumpoff(int argc, char** argv) {
    (void)argc; (void)argv;
    if (!pump_is_ready()) { klog_status("PUMP: NO USB-SERIAL ADAPTER ATTACHED", 0xFF0000); return; }
    char reply[PUMP_MAX_MSG];
    int r = pump_stop(reply, sizeof(reply));
    pump_report("stop", r, reply);
}

void cmd_pumpspeed(int argc, char** argv) {
    (void)argc; (void)argv;
    if (!pump_is_ready()) { klog_status("PUMP: NO USB-SERIAL ADAPTER ATTACHED", 0xFF0000); return; }
    char reply[PUMP_MAX_MSG];
    int r = pump_query_speed(reply, sizeof(reply));
    pump_report("speed", r, reply);
}

void cmd_pumpfull(int argc, char** argv) {
    (void)argc; (void)argv;
    if (!pump_is_ready()) { klog_status("PUMP: NO USB-SERIAL ADAPTER ATTACHED", 0xFF0000); return; }
    char reply[PUMP_MAX_MSG];
    int r = pump_target_full_speed(reply, sizeof(reply));
    pump_report("target-full", r, reply);
}

void cmd_pumpstandby(int argc, char** argv) {
    (void)argc; (void)argv;
    if (!pump_is_ready()) { klog_status("PUMP: NO USB-SERIAL ADAPTER ATTACHED", 0xFF0000); return; }
    char reply[PUMP_MAX_MSG];
    int r = pump_target_standby_speed(reply, sizeof(reply));
    pump_report("target-standby", r, reply);
}

void cmd_pumptype(int argc, char** argv) {
    (void)argc; (void)argv;
    if (!pump_is_ready()) { klog_status("PUMP: NO USB-SERIAL ADAPTER ATTACHED", 0xFF0000); return; }
    char reply[PUMP_MAX_MSG];
    int r = pump_query_pump_type(reply, sizeof(reply));
    pump_report("type", r, reply);
}

void cmd_pumpcmd(int argc, char** argv) {
    if (argc < 3) {
        kklog("Usage: pumpcmd <!|?> <BODY, e.g. C852 1>\n");
        return;
    }
    if (!pump_is_ready()) { klog_status("PUMP: NO USB-SERIAL ADAPTER ATTACHED", 0xFF0000); return; }
    char start = argv[1][0];
    if (start != '!' && start != '?') {
        kklog("First arg must be '!' (store/command) or '?' (query)\n");
        return;
    }
    char reply[PUMP_MAX_MSG];
    int r = pump_send_command(start, argv[2], reply, sizeof(reply));
    pump_report("pumpcmd", r, reply);
}

extern volatile uint32_t system_ticks;

static void delay_ms(uint32_t ms) {
    uint32_t target = system_ticks + ms;
    while (system_ticks < target) {
        asm volatile("hlt");
    }
}

void cmd_blink(int argc, char** argv) {
    usb_device_t* dev = pl2303_get_active();
    if (!dev) { klog_status("BLINK: NO USB-SERIAL ADAPTER ATTACHED", 0xFF0000); return; }

    int times = (argc >= 2) ? atoi(argv[1]) : 5;
    int period_ms = (argc >= 3) ? atoi(argv[2]) : 500;
    if (times <= 0) times = 5;
    if (period_ms <= 0) period_ms = 500;

    kklogf("blink: toggling DTR x%d (%dms period)\n", times, period_ms);
    pl2303_set_control_lines(dev, 1, 0);

}

void cmd_debug(int argc, char** argv) {
    vesa_clear(0x000000);
    klog("MOUSE X:");
    kklogf("%d", mouse_x);
    klog("MOUSE Y:");
    kklogf("%d", mouse_y);
}

void cmd_scriber(int argc, char **argv) {
    app_scriber(argc > 1 ? argv[1] : NULL);
}

command_t commands[] = {
    {"help", cmd_help},
    {"clear", cmd_clear},
    {"reboot", cmd_reboot},
    {"cow", cmd_cow},
    {"meow", cmd_meow},
    {"cat", cmd_cat},
    {"ld", cmd_ld},
    {"partls", cmd_partls},
    {"partmk", cmd_partmk},
    {"partrm", cmd_partrm},
    {"partfmt", cmd_partfmt},
    {"partuse", cmd_partuse},
    {"fd", cmd_find},
    {"read", cmd_read},
    {"ls", cmd_ls},
    {"pwd", cmd_pwd},
    {"mkdir", cmd_mkdir},
    {"rm", cmd_rm},
    {"cp", cmd_cp},
    {"mv", cmd_mv},
    {"touch", cmd_touch},
    {"echo", cmd_echo},
    {"printf", cmd_printf},
    {"head", cmd_head},
    {"tail", cmd_tail},
    {"wc", cmd_wc},
    {"grep", cmd_grep},
    {"sort", cmd_sort},
    {"uniq", cmd_uniq},
    {"true", cmd_true},
    {"false", cmd_false},
    {"whoami", cmd_whoami},
    {"uname", cmd_uname},
    {"basename", cmd_basename},
    {"dirname", cmd_dirname},
    {"which", cmd_which},
    {"date", cmd_time},
    {"lib", library},
    {"wr", cmd_wr},
    {"time", cmd_time},
    {"format", cmd_format},
    {"fs", cmd_fs},
    {"mount", cmd_mount},
    {"umount", cmd_umount},
    {"setroot", cmd_setroot},
    {"use", cmd_usedisk},
    {"mem", cmd_mem},
    {"shutdown", cmd_shutdown},
    {"app", cmd_app},
    {"cd", cmd_cd},
    {"usb", cmd_usb},
    {"open", cmd_open},
    {"mustop", cmd_ac97_stop},
    {"mupause", cmd_ac97_pause},
    {"vol", cmd_ac97_set_volume},
    {"sett", cmd_set_timezone},
    {"ss", cmd_send_serial},
    {"pumpon", cmd_pumpon},
    {"pumpoff", cmd_pumpoff},
    {"pumpspeed", cmd_pumpspeed},
    {"pumpfull", cmd_pumpfull},
    {"pumpstandby", cmd_pumpstandby},
    {"pumptype", cmd_pumptype},
    {"pumpcmd", cmd_pumpcmd},
    {"blink", cmd_blink},
    {"debug", cmd_debug},
    {"cc", cmd_cc},
    {"guidemo", cmd_guidemo},
    {"showimage", cmd_showimage},
    {"exec", cmd_exec},
    {"export", cmd_export},
    {"unset", cmd_unset},
    {"printenv", cmd_printenv},
    {"sqlite", cmd_sqlite},
    {"scriber", cmd_scriber},
};

int command_count = sizeof(commands)/sizeof(command_t);
