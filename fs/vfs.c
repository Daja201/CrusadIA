#include "vfs.h"
#include "fs.h"
#include "fat32.h"
#include "part.h"
#include "klog.h"
#include "string.h"
#include "heap.h"
#include "fcntl.h"
#include "unistd.h"
#include "sys/stat.h"
#include "terminal.h"
#include "ps2.h"
#include "ramfs.h"

extern int g_current_drive;
extern superblock_t g_superblock;
extern char g_current_path[];
extern int current_task;

#define COS_MAGIC          0x5A4C534Au
#define COS_NAME_MAX       27
#define HEAD_FLAG_OFFSET   64
#define HEAD_FLAG_MAGIC    0x48454144u
#define VFS_MAX_MOUNTS     12
#define FAT_TMP_MAX        130
#define LOCK_NONE          (-2)

typedef struct {
    uint32_t inode;
    char     name[28];
} cos_dirent_t;

typedef struct {
    int         used;
    int         drive;
    int         fs;
    uint32_t    part_lba;
    uint32_t    seq;
    int         open_count;
    int         bound_head;
    char        mountpoint[VFS_PATH_MAX];
    char        rel_base[VFS_PATH_MAX];
    fat32_fs_t  fat;
    ramfs_fs_t  ram;
} vfs_mount_t;

typedef struct {
    int      used;
    int      mount;
    int      writable;
    int      append;
    uint32_t pos;
    uint32_t size;
    uint32_t id;
    char     rel[VFS_PATH_MAX];
    FILE     stream;
} vfs_file_t;

typedef struct {
    int      is_dir;
    uint32_t size;
    uint32_t id;
} vnode_t;

static vfs_mount_t  s_mounts[VFS_MAX_MOUNTS];
static vfs_file_t   s_files[VFS_MAX_FDS];
static char         s_cwd[VFS_PATH_MAX] = "/usr";
static int          s_cos_loaded = -1;
static uint32_t     s_cos_loaded_part = 0xFFFFFFFFu;
static uint32_t     s_seq = 0;
static fat32_dirent_t s_fat_tmp[FAT_TMP_MAX];
static int          s_head_drive = -1;
static uint32_t     s_head_part = 0;

static volatile int s_lock = 0;
static volatile int s_owner = LOCK_NONE;
static int          s_depth = 0;

static void lock_wait(void) {
    uint32_t fl;
    uint32_t cs;
    __asm__ volatile("pushfl; popl %0" : "=r"(fl));
    __asm__ volatile("movl %%cs, %0" : "=r"(cs));
    if ((cs & 3) == 0 && !(fl & 0x200)) {
        __asm__ volatile("sti; pause; cli" : : : "memory");
    } else {
        __asm__ volatile("pause" : : : "memory");
    }
}

static void vfs_lock(void) {
    int me = current_task;
    if (s_depth > 0 && s_owner == me) {
        s_depth++;
        return;
    }
    while (__sync_lock_test_and_set(&s_lock, 1)) lock_wait();
    s_owner = me;
    s_depth = 1;
}

static void vfs_unlock(void) {
    if (--s_depth == 0) {
        s_owner = LOCK_NONE;
        __sync_lock_release(&s_lock);
    }
}

void vfs_task_killed(int task) {
    if (s_depth > 0 && s_owner == task) {
        s_depth = 0;
        s_owner = LOCK_NONE;
        __sync_lock_release(&s_lock);
    }
}

static uint16_t rd16(const uint8_t* p) {
    uint16_t v;
    memcpy(&v, p, 2);
    return v;
}

static uint32_t rd32(const uint8_t* p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

static char lc(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static int ci_prefix(const char* s, const char* p, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\0' || lc(s[i]) != lc(p[i])) return 0;
    }
    return 1;
}

static int path_within(const char* path, const char* base) {
    size_t n = strlen(base);
    if (n == 1) return 1;
    if (!ci_prefix(path, base, n)) return 0;
    return path[n] == '\0' || path[n] == '/';
}

static int normalize(const char* in, char* out) {
    char full[VFS_PATH_MAX * 2];
    if (!in || !*in) in = ".";
    if (in[0] == '/') {
        if (strlen(in) >= sizeof(full)) return VFS_E_PATH;
        strcpy(full, in);
    } else {
        if (strlen(s_cwd) + strlen(in) + 2 >= sizeof(full)) return VFS_E_PATH;
        strcpy(full, s_cwd);
        strcat(full, "/");
        strcat(full, in);
    }
    out[0] = '/';
    out[1] = '\0';
    size_t len = 1;
    const char* p = full;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        char comp[VFS_PATH_MAX];
        size_t n = 0;
        while (*p && *p != '/') {
            if (n >= VFS_PATH_MAX - 1) return VFS_E_PATH;
            comp[n++] = *p++;
        }
        comp[n] = '\0';
        if (strcmp(comp, ".") == 0) continue;
        if (strcmp(comp, "..") == 0) {
            if (len > 1) {
                while (len > 1 && out[len - 1] != '/') len--;
                if (len > 1) len--;
                out[len] = '\0';
            }
            continue;
        }
        if (len + n + 2 >= VFS_PATH_MAX) return VFS_E_PATH;
        if (len > 1) out[len++] = '/';
        memcpy(out + len, comp, n);
        len += n;
        out[len] = '\0';
    }
    return 0;
}

static int split_rel(const char* rel, char* parent, char* leaf) {
    size_t n = strlen(rel);
    while (n > 1 && rel[n - 1] == '/') n--;
    if (n <= 1) return -1;
    size_t i = n;
    while (i > 0 && rel[i - 1] != '/') i--;
    size_t ll = n - i;
    if (ll == 0 || ll >= VFS_NAME_MAX) return -1;
    memcpy(leaf, rel + i, ll);
    leaf[ll] = '\0';
    if (i <= 1) {
        parent[0] = '/';
        parent[1] = '\0';
    } else {
        memcpy(parent, rel, i - 1);
        parent[i - 1] = '\0';
    }
    return 0;
}

static int fat_name_ok(const char* s) {
    int base = 0, ext = 0, dot = 0;
    if (!*s) return 0;
    for (; *s; s++) {
        if (*s == '.') {
            if (dot || base == 0) return 0;
            dot = 1;
            continue;
        }
        if (*s == ' ' || *s == '/' || *s == '>') return 0;
        if (dot) ext++; else base++;
    }
    return base <= 8 && ext <= 3;
}

static int name_ok(int fs, const char* leaf) {
    if (fs == VFS_FS_FAT32) return fat_name_ok(leaf);
    return strlen(leaf) > 0 && strlen(leaf) <= COS_NAME_MAX;
}

static int is_fat32_bpb(const uint8_t* s) {
    if (s[510] != 0x55 || s[511] != 0xAA) return 0;
    if (s[0] != 0xEB && s[0] != 0xE9) return 0;
    if (rd16(s + 11) != 512) return 0;
    if (s[13] == 0) return 0;
    if (rd32(s + 36) == 0) return 0;
    if (rd32(s + 44) < 2) return 0;
    return 1;
}

static int detect_ex(int drive, uint32_t* part) {
    if (drive < 0 || drive >= g_active_drives) return VFS_FS_NONE;
    fs_device_t* d = &g_drives[drive];
    uint8_t sec[512];
    uint8_t pb[512];
    fs_set_part_base(0);
    select_drive(d->ata_base, d->is_slave);
    block_read(0, sec);
    *part = 0;
    if (rd32(sec) == COS_MAGIC) return VFS_FS_COSFS;
    if (is_fat32_bpb(sec)) return VFS_FS_FAT32;
    if (sec[510] == 0x55 && sec[511] == 0xAA) {
        for (int i = 0; i < 4; i++) {
            const uint8_t* e = sec + 446 + 16 * i;
            uint8_t type = e[4];
            uint32_t lba = rd32(e + 8);
            if ((type == 0x0B || type == 0x0C) && lba != 0) {
                block_read(lba, pb);
                if (is_fat32_bpb(pb)) {
                    *part = lba;
                    return VFS_FS_FAT32;
                }
            }
        }
    } else {
        part_entry_t table[PART_MAX];
        if (part_table_read(drive, table) != 0) return VFS_FS_NONE;
        for (int i = 0; i < PART_MAX; i++) {
            if (!table[i].used) continue;
            if (table[i].type == PART_TYPE_COS) {
                fs_set_part_base(table[i].start_lba);
                block_read(0, pb);
                fs_set_part_base(0);
                if (rd32(pb) == COS_MAGIC) {
                    *part = table[i].start_lba;
                    return VFS_FS_COSFS;
                }
            }
        }
    }
    return VFS_FS_NONE;
}

static int head_flag_io(int drive, uint32_t part, int write, int clear) {
    fs_device_t* d = &g_drives[drive];
    uint8_t sec[512];
    fs_set_part_base(0);
    select_drive(d->ata_base, d->is_slave);
    block_read(part, sec);
    if (rd32(sec) != COS_MAGIC) return VFS_E_NOFS;
    if (write) {
        uint32_t flag = clear ? 0u : HEAD_FLAG_MAGIC;
        memcpy(sec + HEAD_FLAG_OFFSET, &flag, sizeof(flag));
        block_write(part, sec);
    }
    uint32_t flag;
    memcpy(&flag, sec + HEAD_FLAG_OFFSET, sizeof(flag));
    return flag == HEAD_FLAG_MAGIC ? 1 : 0;
}

static vfs_mount_t* find_by_drive(int drive) {
    for (int i = 0; i < VFS_MAX_MOUNTS; i++) {
        if (s_mounts[i].used && s_mounts[i].drive == drive) return &s_mounts[i];
    }
    return 0;
}

static vfs_mount_t* find_mount_exact(const char* abs) {
    for (int i = 0; i < VFS_MAX_MOUNTS; i++) {
        if (s_mounts[i].used && strcasecmp(s_mounts[i].mountpoint, abs) == 0) return &s_mounts[i];
    }
    return 0;
}

static vfs_mount_t* find_mount(const char* abs, char* rel) {
    vfs_mount_t* best = 0;
    size_t best_len = 0;
    for (int i = 0; i < VFS_MAX_MOUNTS; i++) {
        vfs_mount_t* m = &s_mounts[i];
        if (!m->used) continue;
        size_t n = strlen(m->mountpoint);
        if (!path_within(abs, m->mountpoint)) continue;
        if (n > best_len) {
            best = m;
            best_len = n;
        }
    }
    if (!best) return 0;
    const char* r = abs + best_len;
    if (*r == '\0') r = "/";
    if (best->rel_base[0]) {
        if (strcmp(r, "/") == 0) strcpy(rel, best->rel_base);
        else {
            strcpy(rel, best->rel_base);
            strcat(rel, r);
        }
    } else {
        strcpy(rel, r);
    }
    return best;
}

static vfs_mount_t* free_slot(void) {
    for (int i = 0; i < VFS_MAX_MOUNTS; i++) {
        if (!s_mounts[i].used) return &s_mounts[i];
    }
    return 0;
}

static void ctx_enter(vfs_mount_t* m) {
    if (m->fs == VFS_FS_RAMFS) return;
    fs_device_t* d = &g_drives[m->drive];
    select_drive(d->ata_base, d->is_slave);
    if (m->fs == VFS_FS_COSFS) {
        fs_set_part_base(m->part_lba);
        if (s_cos_loaded != m->drive || s_cos_loaded_part != m->part_lba) {
            g_current_drive = m->drive;
            init_fs();
            s_cos_loaded = m->drive;
            s_cos_loaded_part = m->part_lba;
        }
        g_current_dir = 0;
    } else {
        fs_set_part_base(0);
        g_fat32 = m->fat;
    }
}

static void ctx_leave(vfs_mount_t* m) {
    if (m->fs == VFS_FS_FAT32) m->fat = g_fat32;
}

static int cos_resolve(const char* rel) {
    uint32_t cur = 0;
    const char* p = rel;
    char comp[VFS_NAME_MAX];
    for (;;) {
        while (*p == '/') p++;
        if (!*p) return (int)cur;
        size_t n = 0;
        while (*p && *p != '/') {
            if (n < VFS_NAME_MAX - 1) comp[n++] = *p;
            p++;
        }
        comp[n] = '\0';
        inode_t dir;
        read_inode((int)cur, &dir);
        if (dir.type != 2) return -1;
        int next = dir_lookup(&dir, comp);
        if (next < 0) return -1;
        cur = (uint32_t)next;
    }
}

static int fat_parent_cluster(const char* parent_rel, uint32_t* dc) {
    if (strcmp(parent_rel, "/") == 0) {
        *dc = g_fat32.root_cluster;
        return 0;
    }
    fat32_dirent_t d;
    if (fat32_stat(parent_rel, &d) != 0) return VFS_E_NOENT;
    if (!(d.attr & FAT32_ATTR_DIR)) return VFS_E_NOTDIR;
    *dc = d.first_cluster ? d.first_cluster : g_fat32.root_cluster;
    return 0;
}

typedef struct {
    int  (*lookup)(vfs_mount_t* m, const char* rel, vnode_t* v);
    int  (*readdir)(vfs_mount_t* m, const char* rel, vfs_dirent_t* out, int max);
    int  (*create)(vfs_mount_t* m, const char* rel, int is_dir, const char* tag);
    int  (*remove)(vfs_mount_t* m, const char* rel);
    long (*read)(vfs_mount_t* m, vfs_file_t* f, uint32_t off, void* buf, uint32_t n);
    long (*write)(vfs_mount_t* m, vfs_file_t* f, uint32_t pos, const uint8_t* data, uint32_t len);
    int  (*truncate)(vfs_mount_t* m, const char* rel, const char* tag);
} fsops_t;

static int ram_lookup(vfs_mount_t* m, const char* rel, vnode_t* v) {
    ramfs_node_t* n;
    if (ramfs_lookup(&m->ram, rel, &n) != 0) return VFS_E_NOENT;
    v->is_dir = ramfs_node_is_dir(n);
    v->size = ramfs_node_size(n);
    v->id = ramfs_node_id(n);
    return 0;
}

static int ram_readdir(vfs_mount_t* m, const char* rel, vfs_dirent_t* out, int max) {
    int n = ramfs_readdir(&m->ram, rel, out, max);
    return n < 0 ? VFS_E_NOENT : n;
}

static int ram_create(vfs_mount_t* m, const char* rel, int is_dir, const char* tag) {
    (void)tag;
    vnode_t v;
    if (ram_lookup(m, rel, &v) == 0) return VFS_E_EXIST;
    int r = is_dir ? ramfs_create_dir(&m->ram, rel) : ramfs_create_file(&m->ram, rel);
    return r == 0 ? 0 : VFS_E_IO;
}

static int ram_remove(vfs_mount_t* m, const char* rel) {
    if (strcmp(rel, "/") == 0) return VFS_E_BUSY;
    vnode_t v;
    if (ram_lookup(m, rel, &v) != 0) return VFS_E_NOENT;
    for (int i = 0; i < VFS_MAX_FDS; i++) {
        if (s_files[i].used && s_mounts[s_files[i].mount].fs == VFS_FS_RAMFS && s_files[i].id == v.id) return VFS_E_BUSY;
    }
    int r = ramfs_remove(&m->ram, rel);
    if (r == -2) return VFS_E_NOTEMPTY;
    return r == 0 ? 0 : VFS_E_NOENT;
}

static long ram_read(vfs_mount_t* m, vfs_file_t* f, uint32_t off, void* buf, uint32_t n) {
    ramfs_node_t* node = (ramfs_node_t*)(uintptr_t)f->id;
    uint32_t r = ramfs_read(&m->ram, node, off, n, (uint8_t*)buf);
    f->size = ramfs_node_size(node);
    return (long)r;
}

static long ram_write(vfs_mount_t* m, vfs_file_t* f, uint32_t pos, const uint8_t* data, uint32_t len) {
    ramfs_node_t* node = (ramfs_node_t*)(uintptr_t)f->id;
    int r = ramfs_write(&m->ram, node, pos, data, len);
    if (r < 0) return VFS_E_IO;
    f->size = ramfs_node_size(node);
    return (long)r;
}

static int ram_truncate(vfs_mount_t* m, const char* rel, const char* tag) {
    (void)tag;
    return ramfs_truncate(&m->ram, rel) == 0 ? 0 : VFS_E_NOENT;
}

static int cos_lookup(vfs_mount_t* m, const char* rel, vnode_t* v) {
    (void)m;
    int idx = cos_resolve(rel);
    if (idx < 0) return VFS_E_NOENT;
    inode_t n;
    read_inode(idx, &n);
    v->is_dir = (n.type == 2);
    v->size = n.size;
    v->id = (uint32_t)idx;
    return 0;
}

static int cos_readdir(vfs_mount_t* m, const char* rel, vfs_dirent_t* out, int max) {
    vnode_t v;
    if (cos_lookup(m, rel, &v) != 0) return VFS_E_NOENT;
    if (!v.is_dir) return VFS_E_NOTDIR;
    inode_t dir;
    read_inode((int)v.id, &dir);
    uint8_t buf[512];
    int per_block = 512 / (int)sizeof(cos_dirent_t);
    int n = 0;
    for (int b = 0; b < INODE_DIRECT; b++) {
        uint32_t lba = dir.direct[b];
        if (lba == 0) continue;
        block_read(lba, buf);
        cos_dirent_t* e = (cos_dirent_t*)buf;
        for (int i = 0; i < per_block; i++) {
            if (e[i].inode == 0 || e[i].inode >= g_superblock.inode_count) continue;
            if (n >= max) return n;
            inode_t child;
            read_inode((int)e[i].inode, &child);
            memset(&out[n], 0, sizeof(out[n]));
            strncpy(out[n].name, e[i].name, sizeof(e[i].name));
            out[n].name[sizeof(e[i].name)] = '\0';
            out[n].is_dir = (child.type == 2);
            out[n].size = child.size;
            n++;
        }
    }
    return n;
}

static int cos_create(vfs_mount_t* m, const char* rel, int is_dir, const char* tag) {
    char parent[VFS_PATH_MAX];
    char leaf[VFS_NAME_MAX];
    if (split_rel(rel, parent, leaf) != 0) return VFS_E_NAME;
    if (!name_ok(m->fs, leaf)) return VFS_E_NAME;
    vnode_t v;
    if (cos_lookup(m, rel, &v) == 0) return VFS_E_EXIST;
    int p = cos_resolve(parent);
    if (p < 0) return VFS_E_NOENT;
    inode_t pn;
    read_inode(p, &pn);
    if (pn.type != 2) return VFS_E_NOTDIR;
    if (is_dir) {
        if (fs_create_dir(leaf, (uint32_t)p) < 0) return VFS_E_IO;
    } else {
        g_current_dir = (uint32_t)p;
        uint32_t r = fs_create_file(leaf, tag);
        g_current_dir = 0;
        if ((int32_t)r < 0) return VFS_E_IO;
    }
    return cos_resolve(rel) < 0 ? VFS_E_IO : 0;
}

static int cos_remove(vfs_mount_t* m, const char* rel) {
    char parent[VFS_PATH_MAX];
    char leaf[VFS_NAME_MAX];
    if (strcmp(rel, "/") == 0) return VFS_E_BUSY;
    if (split_rel(rel, parent, leaf) != 0) return VFS_E_NAME;
    vnode_t v;
    if (cos_lookup(m, rel, &v) != 0) return VFS_E_NOENT;
    int p = cos_resolve(parent);
    if (p < 0) return VFS_E_NOENT;
    if (v.is_dir && !fs_dir_is_empty(v.id)) return VFS_E_NOTEMPTY;
    return fs_delete_in((uint32_t)p, leaf) < 0 ? VFS_E_IO : 0;
}

static long cos_read(vfs_mount_t* m, vfs_file_t* f, uint32_t off, void* buf, uint32_t n) {
    (void)m;
    inode_t node;
    read_inode((int)f->id, &node);
    f->size = node.size;
    return (long)fs_read(f->id, &node, off, n, (uint8_t*)buf);
}

static long cos_write(vfs_mount_t* m, vfs_file_t* f, uint32_t pos, const uint8_t* data, uint32_t len) {
    (void)m;
    if (len == 0) return 0;
    int w = fs_write(f->id, pos, data, len);
    if (w < 0) return VFS_E_IO;
    inode_t n;
    read_inode((int)f->id, &n);
    f->size = n.size;
    return (long)w;
}

static int cos_truncate(vfs_mount_t* m, const char* rel, const char* tag) {
    char parent[VFS_PATH_MAX];
    char leaf[VFS_NAME_MAX];
    if (split_rel(rel, parent, leaf) != 0) return VFS_E_NAME;
    int idx = cos_resolve(rel);
    int p = cos_resolve(parent);
    if (idx < 0 || p < 0) return VFS_E_NOENT;
    inode_t n;
    read_inode(idx, &n);
    char keep[TAG_LEN + 1];
    memset(keep, 0, sizeof(keep));
    if (n.main_tag[0]) strncpy(keep, n.main_tag, TAG_LEN);
    else strncpy(keep, tag, TAG_LEN);
    if (fs_delete_in((uint32_t)p, leaf) < 0) return VFS_E_IO;
    return cos_create(m, rel, 0, keep);
}

static int fat_lookup(vfs_mount_t* m, const char* rel, vnode_t* v) {
    (void)m;
    if (strcmp(rel, "/") == 0) {
        v->is_dir = 1;
        v->size = 0;
        v->id = g_fat32.root_cluster;
        return 0;
    }
    fat32_dirent_t d;
    if (fat32_stat(rel, &d) != 0) return VFS_E_NOENT;
    v->is_dir = (d.attr & FAT32_ATTR_DIR) != 0;
    v->size = d.size;
    v->id = d.first_cluster;
    return 0;
}

static int fat_readdir(vfs_mount_t* m, const char* rel, vfs_dirent_t* out, int max) {
    vnode_t v;
    if (fat_lookup(m, rel, &v) != 0) return VFS_E_NOENT;
    if (!v.is_dir) return VFS_E_NOTDIR;
    int n = 0;
    int want = max + 2;
    if (want > FAT_TMP_MAX) want = FAT_TMP_MAX;
    int got = fat32_list_dir(v.id, s_fat_tmp, want);
    if (got < 0) return VFS_E_IO;
    for (int i = 0; i < got && n < max; i++) {
        if (strcmp(s_fat_tmp[i].name, ".") == 0 || strcmp(s_fat_tmp[i].name, "..") == 0) continue;
        memset(&out[n], 0, sizeof(out[n]));
        strncpy(out[n].name, s_fat_tmp[i].name, VFS_NAME_MAX - 1);
        out[n].is_dir = (s_fat_tmp[i].attr & FAT32_ATTR_DIR) != 0;
        out[n].size = s_fat_tmp[i].size;
        n++;
    }
    return n;
}

static int fat_create(vfs_mount_t* m, const char* rel, int is_dir, const char* tag) {
    (void)tag;
    char parent[VFS_PATH_MAX];
    char leaf[VFS_NAME_MAX];
    if (split_rel(rel, parent, leaf) != 0) return VFS_E_NAME;
    if (!name_ok(m->fs, leaf)) return VFS_E_NAME;
    vnode_t v;
    if (fat_lookup(m, rel, &v) == 0) return VFS_E_EXIST;
    uint32_t dc;
    int r = fat_parent_cluster(parent, &dc);
    if (r) return r;
    if (is_dir) return fat32_create_dir(dc, leaf) != 0 ? VFS_E_IO : 0;
    return fat32_write_file(dc, leaf, (const uint8_t*)"", 0) != 0 ? VFS_E_IO : 0;
}

static int fat_remove(vfs_mount_t* m, const char* rel) {
    char parent[VFS_PATH_MAX];
    char leaf[VFS_NAME_MAX];
    if (strcmp(rel, "/") == 0) return VFS_E_BUSY;
    if (split_rel(rel, parent, leaf) != 0) return VFS_E_NAME;
    vnode_t v;
    if (fat_lookup(m, rel, &v) != 0) return VFS_E_NOENT;
    uint32_t dc;
    int r = fat_parent_cluster(parent, &dc);
    if (r) return r;
    if (v.is_dir) {
        int rc = fat32_remove_dir(dc, leaf);
        if (rc == -2) return VFS_E_NOTEMPTY;
        return rc == 0 ? 0 : VFS_E_IO;
    }
    return fat32_delete_file(dc, leaf) == 0 ? 0 : VFS_E_IO;
}

static long fat_read(vfs_mount_t* m, vfs_file_t* f, uint32_t off, void* buf, uint32_t n) {
    (void)m;
    fat32_dirent_t d;
    memset(&d, 0, sizeof(d));
    d.first_cluster = f->id;
    d.size = f->size;
    return (long)fat32_read(&d, off, n, (uint8_t*)buf);
}

static long fat_write(vfs_mount_t* m, vfs_file_t* f, uint32_t pos, const uint8_t* data, uint32_t len) {
    (void)m;
    char parent[VFS_PATH_MAX];
    char leaf[VFS_NAME_MAX];
    uint32_t dc;
    if (len == 0) return 0;
    if (split_rel(f->rel, parent, leaf) != 0) return VFS_E_NAME;
    if (fat_parent_cluster(parent, &dc) != 0) return VFS_E_IO;
    if (pos == f->size) {
        if (fat32_append_file(dc, leaf, data, len) != 0) return VFS_E_IO;
    } else {
        uint32_t end = pos + len;
        uint32_t total = end > f->size ? end : f->size;
        uint8_t* buf = (uint8_t*)malloc(total);
        if (!buf) return VFS_E_IO;
        memset(buf, 0, total);
        if (f->size) {
            fat32_dirent_t d;
            memset(&d, 0, sizeof(d));
            d.first_cluster = f->id;
            d.size = f->size;
            if (fat32_read(&d, 0, f->size, buf) != f->size) {
                free(buf);
                return VFS_E_IO;
            }
        }
        memcpy(buf + pos, data, len);
        int rc = fat32_write_file(dc, leaf, buf, total);
        free(buf);
        if (rc != 0) return VFS_E_IO;
    }
    fat32_dirent_t fresh;
    if (fat32_stat(f->rel, &fresh) != 0) return VFS_E_IO;
    f->id = fresh.first_cluster;
    f->size = fresh.size;
    return (long)len;
}

static int fat_truncate(vfs_mount_t* m, const char* rel, const char* tag) {
    (void)m;
    (void)tag;
    char parent[VFS_PATH_MAX];
    char leaf[VFS_NAME_MAX];
    if (split_rel(rel, parent, leaf) != 0) return VFS_E_NAME;
    uint32_t dc;
    int r = fat_parent_cluster(parent, &dc);
    if (r) return r;
    return fat32_write_file(dc, leaf, (const uint8_t*)"", 0) != 0 ? VFS_E_IO : 0;
}

static const fsops_t s_fsops[] = {
    [VFS_FS_COSFS] = { cos_lookup, cos_readdir, cos_create, cos_remove, cos_read, cos_write, cos_truncate },
    [VFS_FS_FAT32] = { fat_lookup, fat_readdir, fat_create, fat_remove, fat_read, fat_write, fat_truncate },
    [VFS_FS_RAMFS] = { ram_lookup, ram_readdir, ram_create, ram_remove, ram_read, ram_write, ram_truncate },
};

static void prompt_update(void) {
    size_t n = strlen(s_cwd);
    g_current_path[0] = '>';
    if (n <= 60) {
        strcpy(g_current_path + 1, s_cwd);
    } else {
        strcpy(g_current_path + 1, "...");
        strcpy(g_current_path + 4, s_cwd + n - 56);
    }
}

static int ensure_dir_abs(const char* abs) {
    char rel[VFS_PATH_MAX];
    vfs_mount_t* m = find_mount(abs, rel);
    if (!m) return VFS_E_NOROOT;
    ctx_enter(m);
    vnode_t v;
    int r;
    if (s_fsops[m->fs].lookup(m, rel, &v) == 0) r = v.is_dir ? 0 : VFS_E_NOTDIR;
    else r = s_fsops[m->fs].create(m, rel, 1, 0);
    ctx_leave(m);
    return r;
}

static int remove_abs(const char* abs) {
    char rel[VFS_PATH_MAX];
    vfs_mount_t* m = find_mount(abs, rel);
    if (!m) return VFS_E_NOROOT;
    ctx_enter(m);
    int r = s_fsops[m->fs].remove(m, rel);
    ctx_leave(m);
    return r;
}

static int drive_refs(int drive, const vfs_mount_t* except) {
    int n = 0;
    for (int i = 0; i < VFS_MAX_MOUNTS; i++) {
        if (s_mounts[i].used && s_mounts[i].drive == drive && &s_mounts[i] != except) n++;
    }
    return n;
}

static vfs_mount_t* find_last_by_drive(int drive) {
    vfs_mount_t* best = 0;
    for (int i = 0; i < VFS_MAX_MOUNTS; i++) {
        vfs_mount_t* m = &s_mounts[i];
        if (!m->used || m->drive != drive) continue;
        if (!best || m->seq > best->seq) best = m;
    }
    return best;
}

static int target_ok(const char* t) {
    size_t n = strlen(t);
    return n > 1 && n < VFS_MOUNT_PATH_MAX && t[0] == '/';
}

static int mount_backend(vfs_mount_t* m, int drive, int fs, uint32_t part) {
    fs_device_t* d = &g_drives[drive];
    memset(m, 0, sizeof(*m));
    m->drive = drive;
    m->fs = fs;
    m->part_lba = part;
    select_drive(d->ata_base, d->is_slave);
    if (fs == VFS_FS_COSFS) {
        fs_set_part_base(part);
        s_cos_loaded = -1;
        g_current_drive = drive;
        init_fs();
        if (g_superblock.magic != COS_MAGIC) { fs_set_part_base(0); return VFS_E_IO; }
        s_cos_loaded = drive;
        s_cos_loaded_part = part;
        return 0;
    }
    fs_set_part_base(0);
    if (fat32_mount(part) != 0) return VFS_E_IO;
    m->fat = g_fat32;
    return 0;
}

static void backend_unmount(vfs_mount_t* m) {
    if (m->fs == VFS_FS_RAMFS) return;
    if (drive_refs(m->drive, m) > 0) return;
    if (m->fs == VFS_FS_COSFS) {
        if (s_cos_loaded == m->drive && s_cos_loaded_part == m->part_lba) s_cos_loaded = -1;
        return;
    }
    ctx_enter(m);
    fat32_unmount();
}

static int do_mount(int drive, const char* t) {
    if (!target_ok(t) || strcmp(t, "/") == 0) return VFS_E_TARGET;
    if (find_mount_exact(t)) return VFS_E_BUSY;
    uint32_t part = 0;
    int fs = detect_ex(drive, &part);
    if (fs == VFS_FS_NONE) return VFS_E_NOFS;
    vfs_mount_t* slot = free_slot();
    if (!slot) return VFS_E_BUSY;
    int r = ensure_dir_abs(t);
    if (r) return r;
    r = mount_backend(slot, drive, fs, part);
    if (r) return r;
    strcpy(slot->mountpoint, t);
    slot->used = 1;
    slot->seq = ++s_seq;
    return 0;
}

static int cwd_fix_after_unmount(const char* mp) {
    if (path_within(s_cwd, mp)) {
        strcpy(s_cwd, "/usr");
        prompt_update();
        return 1;
    }
    return 0;
}

static int do_umount(const char* what) {
    vfs_mount_t* m = 0;
    char abs[VFS_PATH_MAX];
    if (!what || !*what) return VFS_E_NOTMOUNTED;
    int d = (what[0] != '/') ? vfs_parse_drive(what) : -1;
    if (d >= 0) m = find_last_by_drive(d);
    else {
        int r = normalize(what, abs);
        if (r) return r;
        m = find_mount_exact(abs);
    }
    if (!m) return VFS_E_NOTMOUNTED;
    if (strcmp(m->mountpoint, "/") == 0) return VFS_CANT_UMOUNT;
    if (m->bound_head) return VFS_E_BUSY;
    int idx = (int)(m - s_mounts);
    for (int i = 0; i < VFS_MAX_MOUNTS; i++) {
        if (i == idx || !s_mounts[i].used) continue;
        if (path_within(s_mounts[i].mountpoint, m->mountpoint)) return VFS_E_BUSY;
    }
    for (int i = 0; i < VFS_MAX_FDS; i++) {
        if (s_files[i].used && s_files[i].mount == idx) return VFS_E_BUSY;
    }
    char mp[VFS_PATH_MAX];
    strcpy(mp, m->mountpoint);
    backend_unmount(m);
    m->used = 0;
    cwd_fix_after_unmount(mp);
    return 0;
}

static int do_format(int drive, int fs) {
    fs_device_t* d = &g_drives[drive];
    select_drive(d->ata_base, d->is_slave);
    if (fs == VFS_FS_COSFS) {
        if (d->total_sectors < 1024) return VFS_E_TOOSMALL;
        fs_set_part_base(0);
        fs_set_format_limit(0);
        s_cos_loaded = -1;
        g_current_drive = drive;
        qformat_fs();
        g_current_dir = 0;
        s_cos_loaded = (g_superblock.magic == COS_MAGIC) ? drive : -1;
        s_cos_loaded_part = (s_cos_loaded >= 0) ? 0u : 0xFFFFFFFFu;
        return s_cos_loaded < 0 ? VFS_E_IO : 0;
    }
    fs_set_part_base(0);
    if (d->total_sectors == 0) return VFS_E_NODRIVE;
    if (fat32_format(0, d->total_sectors, 0) != 0) return VFS_E_TOOSMALL;
    fat32_unmount();
    return 0;
}

static int do_format_part(int drive, int fs, uint32_t start_lba, uint32_t sector_count) {
    fs_device_t* d = &g_drives[drive];
    select_drive(d->ata_base, d->is_slave);
    if (fs == VFS_FS_COSFS) {
        if (sector_count < 1024) return VFS_E_TOOSMALL;
        fs_set_part_base(start_lba);
        fs_set_format_limit(sector_count);
        s_cos_loaded = -1;
        g_current_drive = drive;
        qformat_fs();
        fs_set_format_limit(0);
        g_current_dir = 0;
        s_cos_loaded = (g_superblock.magic == COS_MAGIC) ? drive : -1;
        s_cos_loaded_part = (s_cos_loaded >= 0) ? start_lba : 0xFFFFFFFFu;
        if (s_cos_loaded < 0) { fs_set_part_base(0); return VFS_E_IO; }
        return 0;
    }
    fs_set_part_base(0);
    if (sector_count == 0) return VFS_E_NODRIVE;
    if (fat32_format(start_lba, sector_count, 0) != 0) return VFS_E_TOOSMALL;
    fat32_unmount();
    return 0;
}

static int do_mount_part(int drive, int index, const char* t) {
    if (!target_ok(t) || strcmp(t, "/") == 0) return VFS_E_TARGET;
    if (find_mount_exact(t)) return VFS_E_BUSY;
    part_entry_t table[PART_MAX];
    if (part_table_read(drive, table) != 0) return VFS_E_NODRIVE;
    if (index < 0 || index >= PART_MAX || !table[index].used) return VFS_E_NOFS;
    int fs;
    if (table[index].type == PART_TYPE_FAT32) fs = VFS_FS_FAT32;
    else if (table[index].type == PART_TYPE_COS) fs = VFS_FS_COSFS;
    else return VFS_E_FSNAME;
    uint32_t part = table[index].start_lba;
    vfs_mount_t* slot = free_slot();
    if (!slot) return VFS_E_BUSY;
    int r = ensure_dir_abs(t);
    if (r) return r;
    r = mount_backend(slot, drive, fs, part);
    if (r) return r;
    strcpy(slot->mountpoint, t);
    slot->used = 1;
    slot->seq = ++s_seq;
    return 0;
}

static vfs_file_t* fget(int fd) {
    if (fd < 0 || fd >= VFS_MAX_FDS || !s_files[fd].used) return 0;
    return &s_files[fd];
}

static int open_locked(const char* path, int flags, const char* tag) {
    char abs[VFS_PATH_MAX];
    char rel[VFS_PATH_MAX];
    int r = normalize(path, abs);
    if (r) return r;
    vfs_mount_t* m = find_mount(abs, rel);
    if (!m) return VFS_E_NOROOT;
    int slot = -1;
    for (int i = 0; i < VFS_MAX_FDS; i++) {
        if (!s_files[i].used) {
            slot = i;
            break;
        }
    }
    if (slot < 0) return VFS_E_MFILE;
    int writable = (flags & 3) != 0;
    vnode_t v;
    ctx_enter(m);
    int exists = (s_fsops[m->fs].lookup(m, rel, &v) == 0);
    r = 0;
    if (exists && v.is_dir) {
        r = VFS_E_ISDIR;
    } else if (!exists) {
        if (flags & O_CREAT) {
            r = s_fsops[m->fs].create(m, rel, 0, tag);
            if (!r) r = s_fsops[m->fs].lookup(m, rel, &v);
        } else {
            r = VFS_E_NOENT;
        }
    } else if ((flags & O_CREAT) && (flags & O_EXCL)) {
        r = VFS_E_EXIST;
    } else if ((flags & O_TRUNC) && writable) {
        r = s_fsops[m->fs].truncate(m, rel, tag);
        if (!r) r = s_fsops[m->fs].lookup(m, rel, &v);
    }
    ctx_leave(m);
    if (r) return r;
    vfs_file_t* f = &s_files[slot];
    memset(f, 0, sizeof(*f));
    f->used = 1;
    f->mount = (int)(m - s_mounts);
    f->writable = writable;
    f->append = (flags & O_APPEND) != 0;
    f->size = v.size;
    f->id = v.id;
    f->pos = f->append ? f->size : 0;
    strcpy(f->rel, rel);
    f->stream.eof = 0;
    m->open_count++;
    return slot;
}

int vfs_drive_count(void) {
    return g_active_drives;
}

uint32_t vfs_drive_size_mb(int drive) {
    if (drive < 0 || drive >= g_active_drives) return 0;
    return g_drives[drive].total_sectors / 2048;
}

const char* vfs_drive_bus(int drive) {
    if (drive < 0 || drive >= g_active_drives) return "ata";
    return g_drives[drive].ata_base == SATA_DRIVE_MARKER ? "sata" : "ata";
}

int vfs_parse_drive_part(const char* s, int* part_out) {
    if (part_out) *part_out = -1;
    if (!s || !*s) return -1;
    if (s[0] == 'd' || s[0] == 'D') s++;
    int v = 0;
    int digits = 0;
    for (; *s && *s != '.' && *s != 'p'; s++) {
        if (*s < '0' || *s > '9') return -1;
        v = v * 10 + (*s - '0');
        digits++;
        if (v > 99) return -1;
    }
    if (!digits) return -1;
    if (*s == '.' || *s == 'p') {
        s++;
        int p = 0;
        int pdigits = 0;
        for (; *s; s++) {
            if (*s < '0' || *s > '9') return -1;
            p = p * 10 + (*s - '0');
            pdigits++;
            if (p >= PART_MAX) return -1;
        }
        if (!pdigits) return -1;
        if (part_out) *part_out = p;
    }
    if (v >= g_active_drives) return -1;
    return v;
}

int vfs_parse_drive(const char* s) {
    return vfs_parse_drive_part(s, 0);
}

int vfs_detect(int drive) {
    vfs_lock();
    uint32_t part;
    int fs = detect_ex(drive, &part);
    vfs_unlock();
    return fs;
}

const char* vfs_fs_name(int fs) {
    if (fs == VFS_FS_COSFS) return "cosfs";
    if (fs == VFS_FS_FAT32) return "fat32";
    return "unknown";
}

const char* vfs_strerror(int err) {
    switch (err) {
        case VFS_OK:            return "ok";
        case VFS_E_NODRIVE:     return "no such drive";
        case VFS_E_NOFS:        return "no known filesystem on drive (use format)";
        case VFS_E_MOUNTED:     return "drive is mounted (unmount it first)";
        case VFS_E_NOROOT:      return "no root drive mounted (mount <drive> / first)";
        case VFS_E_TARGET:      return "bad mount target (use / or an absolute path shorter than 48 characters)";
        case VFS_E_BUSY:        return "busy or already in use";
        case VFS_E_NOTMOUNTED:  return "not mounted";
        case VFS_E_IO:          return "i/o error";
        case VFS_E_FSNAME:      return "unknown filesystem (use fat32 or cos)";
        case VFS_E_TOOSMALL:    return "drive too small for this filesystem";
        case VFS_E_NAME:        return "invalid or too long name";
        case VFS_E_NOENT:       return "no such file or directory";
        case VFS_E_EXIST:       return "already exists";
        case VFS_E_NOTDIR:      return "not a directory";
        case VFS_E_ISDIR:       return "is a directory";
        case VFS_E_PATH:        return "invalid path";
        case VFS_E_NOTEMPTY:    return "directory not empty";
        case VFS_E_MFILE:       return "too many open files";
        case VFS_E_BADF:        return "bad file descriptor";
        case VFS_E_NOTSUP:      return "not supported on this filesystem";
        case VFS_CANT_UMOUNT:   return "cannot unmount root filesystem";
        default:                return "unknown error";
    }
}

const char* vfs_drive_mountpoint(int drive) {
    vfs_mount_t* m = find_by_drive(drive);
    return m ? m->mountpoint : 0;
}

int vfs_mount(const char* drive, const char* target) {
    int part = -1;
    int d = vfs_parse_drive_part(drive, &part);
    if (d < 0) return VFS_E_NODRIVE;
    vfs_lock();
    char t[VFS_PATH_MAX];
    if (!target || !*target) {
        char num[8];
        itoa(d, num, 10);
        strcpy(t, "/mnt/d");
        strcat(t, num);
        if (part >= 0) {
            itoa(part, num, 10);
            strcat(t, "p");
            strcat(t, num);
        }
    } else {
        int r0 = normalize(target, t);
        if (r0) { vfs_unlock(); return r0; }
    }
    if (part >= 0) {
        int rp = do_mount_part(d, part, t);
        vfs_unlock();
        return rp;
    }
    int r = do_mount(d, t);
    vfs_unlock();
    return r;
}

int vfs_umount(const char* what) {
    vfs_lock();
    int r = do_umount(what);
    vfs_unlock();
    return r;
}

int vfs_format(const char* drive, const char* fsname) {
    int part = -1;
    int d = vfs_parse_drive_part(drive, &part);
    if (d < 0) return VFS_E_NODRIVE;
    if (part >= 0) return vfs_format_part(drive, part, fsname);
    int fs;
    if (!fsname) return VFS_E_FSNAME;
    if (strcasecmp(fsname, "cosfs") == 0 || strcasecmp(fsname, "cos") == 0) fs = VFS_FS_COSFS;
    else if (strcasecmp(fsname, "fat32") == 0 || strcasecmp(fsname, "fat") == 0) fs = VFS_FS_FAT32;
    else return VFS_E_FSNAME;
    vfs_lock();
    int r;
    if (drive_refs(d, 0) > 0) r = VFS_E_MOUNTED;
    else r = do_format(d, fs);
    vfs_unlock();
    return r;
}

static int partition_mounted(int drive, uint32_t start_lba) {
    for (int i = 0; i < VFS_MAX_MOUNTS; i++) {
        if (s_mounts[i].used && s_mounts[i].drive == drive && s_mounts[i].part_lba == start_lba) return 1;
    }
    return 0;
}

int vfs_part_create(const char* drive, int index, uint32_t start_mb, uint32_t size_mb, const char* fsname) {
    int d = vfs_parse_drive(drive);
    if (d < 0) return VFS_E_NODRIVE;
    uint8_t type;
    if (!fsname) return VFS_E_FSNAME;
    if (strcasecmp(fsname, "cosfs") == 0 || strcasecmp(fsname, "cos") == 0) type = PART_TYPE_COS;
    else if (strcasecmp(fsname, "fat32") == 0 || strcasecmp(fsname, "fat") == 0) type = PART_TYPE_FAT32;
    else return VFS_E_FSNAME;
    if (size_mb == 0) return VFS_E_TOOSMALL;
    vfs_lock();

    uint32_t start_lba = start_mb * 2048u;
    uint32_t sector_count = size_mb * 2048u;
    int r = part_create(d, index, start_lba, sector_count, type);
    vfs_unlock();
    if (r == -2) return VFS_E_BUSY;
    if (r != 0) return VFS_E_TOOSMALL;
    return 0;
}

int vfs_part_delete(const char* drive, int index) {
    int d = vfs_parse_drive(drive);
    if (d < 0) return VFS_E_NODRIVE;
    vfs_lock();
    part_entry_t table[PART_MAX];
    int r = part_table_read(d, table);
    if (r == 0) {
        if (index < 0 || index >= PART_MAX || !table[index].used) r = VFS_E_NOENT;
        else if (partition_mounted(d, table[index].start_lba)) r = VFS_E_MOUNTED;
        else r = part_delete(d, index);
    }
    vfs_unlock();
    return r;
}

int vfs_format_part(const char* drive, int index, const char* fsname) {
    int d = vfs_parse_drive(drive);
    if (d < 0) return VFS_E_NODRIVE;
    int fs;
    if (!fsname) return VFS_E_FSNAME;
    if (strcasecmp(fsname, "cosfs") == 0 || strcasecmp(fsname, "cos") == 0) fs = VFS_FS_COSFS;
    else if (strcasecmp(fsname, "fat32") == 0 || strcasecmp(fsname, "fat") == 0) fs = VFS_FS_FAT32;
    else return VFS_E_FSNAME;
    vfs_lock();
    part_entry_t table[PART_MAX];
    int r = part_table_read(d, table);
    if (r == 0) {
        if (index < 0 || index >= PART_MAX || !table[index].used) r = VFS_E_NOENT;
        else if (partition_mounted(d, table[index].start_lba)) r = VFS_E_MOUNTED;
        else r = do_format_part(d, fs, table[index].start_lba, table[index].sector_count);
    } else {
        r = VFS_E_NODRIVE;
    }
    vfs_unlock();
    return r;
}

int vfs_mount_count(void) {
    vfs_lock();
    int n = 0;
    for (int i = 0; i < VFS_MAX_MOUNTS; i++) if (s_mounts[i].used) n++;
    vfs_unlock();
    return n;
}

int vfs_mount_get(int index, vfs_mount_info_t* out) {
    vfs_lock();
    int r = -1;
    int n = 0;
    for (int i = 0; i < VFS_MAX_MOUNTS; i++) {
        if (!s_mounts[i].used) continue;
        if (n == index) {
            out->drive = s_mounts[i].drive;
            out->fs = s_mounts[i].fs;
            out->part_lba = s_mounts[i].part_lba;
            strcpy(out->mountpoint, s_mounts[i].mountpoint);
            r = 0;
            break;
        }
        n++;
    }
    vfs_unlock();
    return r;
}

const char* vfs_getcwd(void) {
    return s_cwd;
}

int vfs_chdir(const char* path) {
    vfs_lock();
    char abs[VFS_PATH_MAX];
    char rel[VFS_PATH_MAX];
    int r = normalize(path, abs);
    if (!r) {
        vfs_mount_t* m = find_mount(abs, rel);
        if (!m) {
            r = VFS_E_NOROOT;
        } else {
            vnode_t v;
            ctx_enter(m);
            r = s_fsops[m->fs].lookup(m, rel, &v);
            ctx_leave(m);
            if (!r && !v.is_dir) r = VFS_E_NOTDIR;
            if (!r) {
                strcpy(s_cwd, abs);
                prompt_update();
            }
        }
    }
    vfs_unlock();
    return r;
}

int vfs_stat(const char* path, vfs_stat_t* out) {
    vfs_lock();
    char abs[VFS_PATH_MAX];
    char rel[VFS_PATH_MAX];
    int r = normalize(path, abs);
    if (!r) {
        vfs_mount_t* m = find_mount(abs, rel);
        if (!m) {
            r = VFS_E_NOROOT;
        } else {
            vnode_t v;
            ctx_enter(m);
            r = s_fsops[m->fs].lookup(m, rel, &v);
            ctx_leave(m);
            if (!r) {
                out->is_dir = (uint8_t)v.is_dir;
                out->size = v.size;
            }
        }
    }
    vfs_unlock();
    return r;
}

int vfs_readdir(const char* path, vfs_dirent_t* out, int max) {
    vfs_lock();
    char abs[VFS_PATH_MAX];
    char rel[VFS_PATH_MAX];
    int r = normalize(path, abs);
    if (!r) {
        vfs_mount_t* m = find_mount(abs, rel);
        if (!m) {
            r = VFS_E_NOROOT;
        } else {
            ctx_enter(m);
            r = s_fsops[m->fs].readdir(m, rel, out, max);
            ctx_leave(m);
        }
    }
    vfs_unlock();
    return r;
}

int vfs_mkdir(const char* path) {
    vfs_lock();
    char abs[VFS_PATH_MAX];
    char rel[VFS_PATH_MAX];
    int r = normalize(path, abs);
    if (!r) {
        vfs_mount_t* m = find_mount(abs, rel);
        if (!m) {
            r = VFS_E_NOROOT;
        } else if (find_mount_exact(abs)) {
            r = VFS_E_EXIST;
        } else {
            ctx_enter(m);
            r = s_fsops[m->fs].create(m, rel, 1, 0);
            ctx_leave(m);
        }
    }
    vfs_unlock();
    return r;
}

int vfs_remove(const char* path) {
    vfs_lock();
    char abs[VFS_PATH_MAX];
    int r = normalize(path, abs);
    if (!r) {
        if (find_mount_exact(abs)) r = VFS_E_BUSY;
        else r = remove_abs(abs);
    }
    vfs_unlock();
    return r;
}

int vfs_open(const char* path, int flags) {
    vfs_lock();
    int r = open_locked(path, flags, "file");
    vfs_unlock();
    return r;
}

static int vfs_open_tcc(const char* path, int flags) {
    vfs_lock();
    int r = open_locked(path, flags, "tcc");
    vfs_unlock();
    return r;
}

int vfs_close(int fd) {
    vfs_lock();
    vfs_file_t* f = fget(fd);
    int r = VFS_E_BADF;
    if (f) {
        s_mounts[f->mount].open_count--;
        f->used = 0;
        r = 0;
    }
    vfs_unlock();
    return r;
}

long vfs_read(int fd, void* buf, uint32_t count) {
    vfs_lock();
    vfs_file_t* f = fget(fd);
    long r = -1;
    if (f && buf) {
        vfs_mount_t* m = &s_mounts[f->mount];
        ctx_enter(m);
        r = s_fsops[m->fs].read(m, f, f->pos, buf, count);
        ctx_leave(m);
        if (r > 0) f->pos += (uint32_t)r;
    }
    vfs_unlock();
    return r;
}

long vfs_pread(int fd, uint32_t offset, void* buf, uint32_t count) {
    vfs_lock();
    vfs_file_t* f = fget(fd);
    long r = -1;
    if (f && buf) {
        vfs_mount_t* m = &s_mounts[f->mount];
        ctx_enter(m);
        r = s_fsops[m->fs].read(m, f, offset, buf, count);
        ctx_leave(m);
    }
    vfs_unlock();
    return r;
}

long vfs_write(int fd, const void* buf, uint32_t count) {
    vfs_lock();
    vfs_file_t* f = fget(fd);
    long r = -1;
    if (f && f->writable && buf) {
        vfs_mount_t* m = &s_mounts[f->mount];
        if (f->append) f->pos = f->size;
        ctx_enter(m);
        r = s_fsops[m->fs].write(m, f, f->pos, (const uint8_t*)buf, count);
        ctx_leave(m);
        if (r > 0) f->pos += (uint32_t)r;
        if (r < 0) r = -1;
    }
    vfs_unlock();
    return r;
}

long vfs_lseek(int fd, long offset, int whence) {
    vfs_lock();
    vfs_file_t* f = fget(fd);
    long r = -1;
    if (f) {
        long base;
        if (whence == SEEK_SET) base = 0;
        else if (whence == SEEK_CUR) base = (long)f->pos;
        else if (whence == SEEK_END) base = (long)f->size;
        else base = -1;
        if (base >= 0 && base + offset >= 0) {
            f->pos = (uint32_t)(base + offset);
            r = (long)f->pos;
        }
    }
    vfs_unlock();
    return r;
}

long vfs_fsize(int fd) {
    vfs_lock();
    vfs_file_t* f = fget(fd);
    long r = f ? (long)f->size : -1;
    vfs_unlock();
    return r;
}

long vfs_write_file(const char* path, const void* data, uint32_t len, const char* tag, int append) {
    vfs_lock();
    int flags = O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC);
    int fd = open_locked(path, flags, (tag && *tag) ? tag : "file");
    long w = 0;
    if (fd >= 0) {
        if (len > 0) w = vfs_write(fd, data, len);
        vfs_close(fd);
    } else {
        w = fd;
    }
    vfs_unlock();
    if (fd < 0) return fd;
    return w < 0 ? VFS_E_IO : w;
}

int vfs_find_by_tag(const char* tag, uint32_t* results, int max_results) {
    vfs_lock();
    char rel[VFS_PATH_MAX];
    int r;
    vfs_mount_t* m = find_mount(s_cwd, rel);
    if (!m) {
        r = VFS_E_NOROOT;
    } else if (m->fs != VFS_FS_COSFS) {
        r = VFS_E_NOTSUP;
    } else {
        ctx_enter(m);
        r = fs_find_by_tag(tag, results, max_results);
    }
    vfs_unlock();
    return r;
}

void vfs_sync(void) {
    vfs_lock();
    if (s_cos_loaded >= 0) {
        fs_device_t* d = &g_drives[s_cos_loaded];
        select_drive(d->ata_base, d->is_slave);
        save_block_bitmap();
        save_inode_bitmap();
    }
    vfs_unlock();
}

void vfs_shutdown(void) {
    vfs_lock();
    vfs_sync();
    for (int i = VFS_MAX_MOUNTS - 1; i >= 0; i--) {
        vfs_mount_t* m = &s_mounts[i];
        if (!m->used) continue;
        if (m->fs == VFS_FS_RAMFS) ramfs_destroy(&m->ram);
        backend_unmount(m);
        m->used = 0;
    }
    vfs_unlock();
}

static int bind_head(int drive, uint32_t part) {
    for (int i = 0; i < VFS_MAX_MOUNTS; i++) {
        if (s_mounts[i].bound_head) s_mounts[i].used = 0;
    }
    s_head_drive = drive;
    s_head_part = part;
    const char* names[] = { "/cos", "/usr", "/dta" };
    for (int i = 0; i < 3; i++) {
        vfs_mount_t* slot = free_slot();
        if (!slot) return VFS_E_BUSY;
        if (mount_backend(slot, drive, VFS_FS_COSFS, part) != 0) return VFS_E_IO;
        strcpy(slot->mountpoint, names[i]);
        strcpy(slot->rel_base, names[i]);
        slot->bound_head = 1;
        slot->used = 1;
        slot->seq = ++s_seq;
        ctx_enter(slot);
        vnode_t v;
        if (s_fsops[slot->fs].lookup(slot, names[i], &v) != 0) s_fsops[slot->fs].create(slot, names[i], 1, 0);
        ctx_leave(slot);
    }
    return 0;
}

static int cos_volumes(int drive, uint32_t* parts) {
    fs_device_t* d = &g_drives[drive];
    uint8_t sec[512];
    fs_set_part_base(0);
    select_drive(d->ata_base, d->is_slave);
    block_read(0, sec);
    if (rd32(sec) == COS_MAGIC) {
        parts[0] = 0;
        return 1;
    }
    part_entry_t table[PART_MAX];
    if (part_table_read(drive, table) != 0) return 0;
    int n = 0;
    for (int i = 0; i < PART_MAX; i++) {
        if (!table[i].used || table[i].type != PART_TYPE_COS) continue;
        select_drive(d->ata_base, d->is_slave);
        block_read(table[i].start_lba, sec);
        if (rd32(sec) == COS_MAGIC) parts[n++] = table[i].start_lba;
    }
    return n;
}

static int head_copy(const char* path) {
    vfs_mount_t* ram = &s_mounts[0];
    for (int i = 0;; i++) {
        const char* name = ramfs_child(&ram->ram, path, i);
        if (!name) return 0;
        char child[VFS_PATH_MAX];
        if (strlen(path) + strlen(name) + 2 > sizeof(child)) {
            kklogf("head: skipped %s/%s", path, name);
            continue;
        }
        strcpy(child, path);
        strcat(child, "/");
        strcat(child, name);
        vfs_file_t src;
        vnode_t v;
        if (ram_lookup(ram, child, &v) != 0) continue;
        src.id = v.id;
        vfs_stat_t st;
        int exists = vfs_stat(child, &st) == 0;
        if (v.is_dir) {
            if ((exists && !st.is_dir) || (!exists && vfs_mkdir(child) != 0)) {
                kklogf("head: skipped %s", child);
                continue;
            }
            int r = head_copy(child);
            if (r) return r;
            continue;
        }
        int fd = exists ? -1 : vfs_open(child, O_WRONLY | O_CREAT);
        if (fd < 0) {
            kklogf("head: skipped %s", child);
            continue;
        }
        uint8_t buf[512];
        uint32_t off = 0;
        while (off < v.size) {
            long got = ram_read(ram, &src, off, buf, sizeof(buf));
            if (got <= 0 || vfs_write(fd, buf, (uint32_t)got) != got) {
                vfs_close(fd);
                return VFS_E_IO;
            }
            off += (uint32_t)got;
        }
        vfs_close(fd);
    }
}

static int set_head_locked(int drive, int index) {
    uint32_t part = 0;
    if (index >= 0) {
        part_entry_t table[PART_MAX];
        if (part_table_read(drive, table) != 0) return VFS_E_NODRIVE;
        if (index >= PART_MAX || !table[index].used || table[index].type != PART_TYPE_COS) return VFS_E_NOFS;
        part = table[index].start_lba;
    }
    for (int i = 0; i < VFS_MAX_FDS; i++) {
        if (s_files[i].used && s_mounts[s_files[i].mount].bound_head) return VFS_E_BUSY;
    }
    int r = head_flag_io(drive, part, 0, 0);
    if (r < 0) return r;
    for (int i = 0; i < g_active_drives; i++) {
        uint32_t parts[PART_MAX + 1];
        int n = cos_volumes(i, parts);
        for (int j = 0; j < n; j++) {
            head_flag_io(i, parts[j], 1, i != drive || parts[j] != part);
        }
    }
    r = bind_head(drive, part);
    if (r) return r;
    const char* names[] = { "/cos", "/usr", "/dta" };
    for (int i = 0; i < 3 && !r; i++) r = head_copy(names[i]);
    return r;
}

int vfs_set_head(const char* device) {
    int index = -1;
    int drive = vfs_parse_drive_part(device, &index);
    if (drive < 0) return VFS_E_NODRIVE;
    vfs_lock();
    int r = set_head_locked(drive, index);
    vfs_unlock();
    return r;
}

static void automount(void) {
    int fd = vfs_open("/cos/automount.coss", O_RDONLY);
    if (fd < 0) return;
    char text[1024];
    long n = vfs_read(fd, text, sizeof(text) - 1);
    vfs_close(fd);
    if (n <= 0) return;
    text[n] = 0;
    for (char* line = text; *line;) {
        char* end = line;
        while (*end && *end != '\n' && *end != '\r') end++;
        if (*end) *end++ = 0;
        char* target = strchr(line, ' ');
        if (target) *target++ = 0;
        if (*line) {
            int r = vfs_mount(line, target);
            if (r != 0) kklogf("automount: skipped %s: %s", line, vfs_strerror(r));
        }
        line = end;
    }
}

void vfs_init(void) {
    vfs_lock();
    memset(s_mounts, 0, sizeof(s_mounts));
    memset(s_files, 0, sizeof(s_files));
    s_cos_loaded = -1;
    s_head_drive = -1;
    s_head_part = 0;
    s_seq = 0;
    strcpy(s_cwd, "/usr");

    vfs_mount_t* ram = &s_mounts[0];
    memset(ram, 0, sizeof(*ram));
    ramfs_init(&ram->ram);
    ram->used = 1;
    ram->drive = -1;
    ram->fs = VFS_FS_RAMFS;
    ram->seq = ++s_seq;
    strcpy(ram->mountpoint, "/");
    ramfs_create_dir(&ram->ram, "/log");
    ramfs_create_dir(&ram->ram, "/mnt");
    ramfs_create_dir(&ram->ram, "/cos");
    ramfs_create_dir(&ram->ram, "/usr");
    ramfs_create_dir(&ram->ram, "/dta");

    for (int i = 0; i < g_active_drives && s_head_drive < 0; i++) {
        uint32_t parts[PART_MAX + 1];
        int n = cos_volumes(i, parts);
        for (int j = 0; j < n; j++) {
            if (head_flag_io(i, parts[j], 0, 0) != 1) continue;
            bind_head(i, parts[j]);
            break;
        }
    }

    if (s_head_drive >= 0) automount();
    prompt_update();
    vfs_unlock();
}

#define STDIO_FD_IN  0
#define STDIO_FD_OUT 1
#define STDIO_FD_ERR 2

static int is_stdio_fd(int fd) {
    return fd == STDIO_FD_IN || fd == STDIO_FD_OUT || fd == STDIO_FD_ERR;
}

static long stdio_write(const void* buf, size_t count) {
    if (!buf) return -1;
    const char* p = (const char*)buf;
    for (size_t i = 0; i < count; i++) {
        char c[2] = { p[i], 0 };
        klog(c);
    }
    return (long)count;
}

static long stdio_read(void* buf, size_t count) {
    if (!buf || count == 0) return 0;
    char* p = (char*)buf;
    size_t got = 0;
    while (got == 0) {
        int c;
        while (got < count && (c = stdin_getc()) >= 0) {
            p[got++] = (char)c;
            if (c == '\n') break;
        }
        if (got == 0) {
            ps2_poll();
            __asm__ volatile("pause" ::: "memory");
        }
    }
    return (long)got;
}

#define STDIO_FD_COUNT 3

int open(const char* path, int flags, ...) {
    int r = vfs_open_tcc(path, flags);
    return r < 0 ? -1 : r + STDIO_FD_COUNT;
}

int close(int fd) {
    if (is_stdio_fd(fd)) return 0;
    return vfs_close(fd - STDIO_FD_COUNT) < 0 ? -1 : 0;
}

long read(int fd, void* buf, size_t count) {
    if (fd == STDIO_FD_IN) return stdio_read(buf, count);
    if (is_stdio_fd(fd)) return -1;
    return vfs_read(fd - STDIO_FD_COUNT, buf, (uint32_t)count);
}

long write(int fd, const void* buf, size_t count) {
    if (fd == STDIO_FD_OUT || fd == STDIO_FD_ERR) return stdio_write(buf, count);
    if (is_stdio_fd(fd)) return -1;
    return vfs_write(fd - STDIO_FD_COUNT, buf, (uint32_t)count);
}

long lseek(int fd, long offset, int whence) {
    if (is_stdio_fd(fd)) return -1;
    return vfs_lseek(fd - STDIO_FD_COUNT, offset, whence);
}

int unlink(const char* path) {
    vfs_stat_t st;
    if (vfs_stat(path, &st) < 0 || st.is_dir) return -1;
    return vfs_remove(path) < 0 ? -1 : 0;
}

char* getcwd(char* buf, size_t size) {
    if (!buf || strlen(s_cwd) + 1 > size) return 0;
    strcpy(buf, s_cwd);
    return buf;
}

int fstat(int fd, struct stat* st) {
    long sz = vfs_fsize(fd);
    if (sz < 0 || !st) return -1;
    st->st_size = (uint32_t)sz;
    st->st_mode = S_IFREG;
    return 0;
}

int stat(const char* path, struct stat* st) {
    vfs_stat_t vs;
    if (!st || vfs_stat(path, &vs) < 0) return -1;
    st->st_size = vs.size;
    st->st_mode = vs.is_dir ? S_IFDIR : S_IFREG;
    return 0;
}

static int stream_fd(FILE* f) {
    if (!f) return -1;
    for (int i = 0; i < VFS_MAX_FDS; i++) {
        if (f == &s_files[i].stream && s_files[i].used) return i;
    }
    return -1;
}

FILE* fopen(const char* path, const char* mode) {
    int plus = strchr(mode, '+') != 0;
    int flags;
    if (mode[0] == 'w') flags = (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_TRUNC;
    else if (mode[0] == 'a') flags = (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_APPEND;
    else flags = plus ? O_RDWR : O_RDONLY;
    int fd = vfs_open_tcc(path, flags);
    if (fd < 0) return 0;
    return &s_files[fd].stream;
}

FILE* fdopen(int fd, const char* mode) {
    (void)mode;
    if (!fget(fd)) return 0;
    return &s_files[fd].stream;
}

size_t fread(void* ptr, size_t size, size_t nmemb, FILE* f) {
    int fd = stream_fd(f);
    if (fd < 0 || size == 0 || nmemb == 0) return 0;
    uint32_t want = (uint32_t)(size * nmemb);
    long got = vfs_read(fd, ptr, want);
    if (got <= 0) {
        f->eof = 1;
        return 0;
    }
    if ((uint32_t)got < want) f->eof = 1;
    return (size_t)got / size;
}

size_t fwrite(const void* ptr, size_t size, size_t nmemb, FILE* f) {
    int fd = stream_fd(f);
    if (fd < 0 || size == 0 || nmemb == 0) return 0;
    long w = vfs_write(fd, ptr, (uint32_t)(size * nmemb));
    if (w < 0) return 0;
    return (size_t)w / size;
}

int fclose(FILE* f) {
    int fd = stream_fd(f);
    if (fd < 0) return -1;
    return vfs_close(fd) < 0 ? -1 : 0;
}

int fseek(FILE* f, long offset, int whence) {
    int fd = stream_fd(f);
    if (fd < 0) return -1;
    if (vfs_lseek(fd, offset, whence) < 0) return -1;
    f->eof = 0;
    return 0;
}

long ftell(FILE* f) {
    int fd = stream_fd(f);
    if (fd < 0) return -1;
    return vfs_lseek(fd, 0, SEEK_CUR);
}

int feof(FILE* f) {
    if (!f) return 1;
    return f->eof;
}

