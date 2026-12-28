#include "ramfs.h"
#include "heap.h"
#include "string.h"

struct ramfs_node {
    char name[32];
    uint8_t is_dir;
    uint32_t size;
    uint32_t capacity;
    uint8_t* data;
    ramfs_node_t* first_child;
    ramfs_node_t* next;
};

static ramfs_node_t* ramfs_new(const char* name, int is_dir) {
    ramfs_node_t* n = (ramfs_node_t*)calloc(1, sizeof(ramfs_node_t));
    if (!n) return 0;
    if (name) {
        strncpy(n->name, name, sizeof(n->name) - 1);
        n->name[sizeof(n->name) - 1] = 0;
    }
    n->is_dir = (uint8_t)is_dir;
    return n;
}

static ramfs_node_t* ramfs_find_child(ramfs_node_t* dir, const char* name) {
    for (ramfs_node_t* n = dir->first_child; n; n = n->next) {
        if (strcmp(n->name, name) == 0) return n;
    }
    return 0;
}

static ramfs_node_t* ramfs_resolve(ramfs_node_t* root, const char* path) {
    if (!path || path[0] == '\0' || (path[0] == '/' && path[1] == '\0')) return root;
    ramfs_node_t* cur = root;
    const char* p = path;
    char name[32];
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        int n = 0;
        while (*p && *p != '/' && n < 31) name[n++] = *p++;
        name[n] = 0;
        if (!cur->is_dir) return 0;
        cur = ramfs_find_child(cur, name);
        if (!cur) return 0;
    }
    return cur;
}

static void ramfs_free_tree(ramfs_node_t* n) {
    if (!n) return;
    for (ramfs_node_t* c = n->first_child; c;) {
        ramfs_node_t* next = c->next;
        ramfs_free_tree(c);
        c = next;
    }
    if (n->data) free(n->data);
    free(n);
}

static int ramfs_split_parent(const char* path, char* parent, char* leaf) {
    int n = (int)strlen(path);
    while (n > 1 && path[n - 1] == '/') n--;
    if (n <= 1) {
        parent[0] = '/';
        parent[1] = 0;
        leaf[0] = 0;
        int i = 1;
        while (i < n && path[i] != '/') i++;
        int k = 0;
        while (i < n && k < 31) leaf[k++] = path[i++];
        leaf[k] = 0;
        return leaf[0] ? 0 : -1;
    }
    int i = n - 1;
    while (i > 0 && path[i] != '/') i--;
    if (i == 0) {
        parent[0] = '/';
        parent[1] = 0;
    } else {
        memcpy(parent, path, (size_t)i);
        parent[i] = 0;
    }
    int k = 0;
    i++;
    while (i < n && k < 31) leaf[k++] = path[i++];
    leaf[k] = 0;
    return leaf[0] ? 0 : -1;
}

void ramfs_init(ramfs_fs_t* fs) {
    if (!fs) return;
    fs->root = ramfs_new("", 1);
}

void ramfs_destroy(ramfs_fs_t* fs) {
    if (!fs || !fs->root) return;
    ramfs_free_tree(fs->root);
    fs->root = 0;
}

int ramfs_lookup(ramfs_fs_t* fs, const char* path, ramfs_node_t** out) {
    if (!fs || !fs->root || !out) return -1;
    ramfs_node_t* n = ramfs_resolve(fs->root, path);
    if (!n) return -1;
    *out = n;
    return 0;
}

int ramfs_create_dir(ramfs_fs_t* fs, const char* path) {
    char parent[128], leaf[32];
    if (!fs || ramfs_split_parent(path, parent, leaf) != 0) return -1;
    ramfs_node_t* p;
    if (ramfs_lookup(fs, parent, &p) != 0 || !p->is_dir) return -1;
    if (ramfs_find_child(p, leaf)) return -1;
    ramfs_node_t* n = ramfs_new(leaf, 1);
    if (!n) return -1;
    n->next = p->first_child;
    p->first_child = n;
    return 0;
}

int ramfs_create_file(ramfs_fs_t* fs, const char* path) {
    char parent[128], leaf[32];
    if (!fs || ramfs_split_parent(path, parent, leaf) != 0) return -1;
    ramfs_node_t* p;
    if (ramfs_lookup(fs, parent, &p) != 0 || !p->is_dir) return -1;
    if (ramfs_find_child(p, leaf)) return -1;
    ramfs_node_t* n = ramfs_new(leaf, 0);
    if (!n) return -1;
    n->next = p->first_child;
    p->first_child = n;
    return 0;
}

int ramfs_remove(ramfs_fs_t* fs, const char* path) {
    char parent[128], leaf[32];
    if (!fs || ramfs_split_parent(path, parent, leaf) != 0) return -1;
    ramfs_node_t* p;
    if (ramfs_lookup(fs, parent, &p) != 0 || !p->is_dir) return -1;
    ramfs_node_t** link = &p->first_child;
    for (; *link; link = &(*link)->next) {
        if (strcmp((*link)->name, leaf) == 0) {
            ramfs_node_t* n = *link;
            if (n->is_dir && n->first_child) return -2;
            *link = n->next;
            ramfs_free_tree(n);
            return 0;
        }
    }
    return -1;
}

int ramfs_truncate(ramfs_fs_t* fs, const char* path) {
    ramfs_node_t* n;
    if (ramfs_lookup(fs, path, &n) != 0 || n->is_dir) return -1;
    n->size = 0;
    return 0;
}

uint32_t ramfs_read(ramfs_fs_t* fs, ramfs_node_t* node, uint32_t offset, uint32_t size, uint8_t* buffer) {
    (void)fs;
    if (!node || node->is_dir) return 0;
    if (offset >= node->size) return 0;
    if (offset + size > node->size) size = node->size - offset;
    if (size && node->data) memcpy(buffer, node->data + offset, size);
    return size;
}

int ramfs_write(ramfs_fs_t* fs, ramfs_node_t* node, uint32_t offset, const uint8_t* data, uint32_t len) {
    (void)fs;
    if (!node || node->is_dir) return -1;
    uint32_t end = offset + len;
    if (end > node->capacity) {
        uint32_t cap = end + 4095u;
        cap &= ~4095u;
        uint8_t* buf = (uint8_t*)malloc(cap);
        if (!buf) return -1;
        if (node->data) {
            if (node->size) memcpy(buf, node->data, node->size);
            free(node->data);
        }
        node->data = buf;
        node->capacity = cap;
    }
    if (offset > node->size) memset(node->data + node->size, 0, offset - node->size);
    if (len) memcpy(node->data + offset, data, len);
    if (end > node->size) node->size = end;
    return (int)len;
}

int ramfs_readdir(ramfs_fs_t* fs, const char* path, vfs_dirent_t* out, int max) {
    ramfs_node_t* dir;
    if (!fs || ramfs_lookup(fs, path, &dir) != 0 || !dir->is_dir) return -1;
    int n = 0;
    for (ramfs_node_t* c = dir->first_child; c && n < max; c = c->next) {
        memset(&out[n], 0, sizeof(out[n]));
        strncpy(out[n].name, c->name, VFS_NAME_MAX - 1);
        out[n].size = c->size;
        out[n].is_dir = c->is_dir;
        n++;
    }
    return n;
}

uint32_t ramfs_node_size(ramfs_node_t* node) {
    return node ? node->size : 0;
}

int ramfs_node_is_dir(ramfs_node_t* node) {
    return node ? node->is_dir : 0;
}

uint32_t ramfs_node_id(ramfs_node_t* node) {
    return (uint32_t)(uintptr_t)node;
}

const char* ramfs_child(ramfs_fs_t* fs, const char* path, int index) {
    ramfs_node_t* dir;
    if (ramfs_lookup(fs, path, &dir) != 0 || !dir->is_dir) return 0;
    ramfs_node_t* c = dir->first_child;
    while (c && index-- > 0) c = c->next;
    return c ? c->name : 0;
}
