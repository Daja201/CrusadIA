#define _FILE_OFFSET_BITS 64
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define SECTOR_SIZE 512u
#define INODE_SIZE 128u
#define INODE_DIRECT 12u
#define PTRS_PER_BLOCK (SECTOR_SIZE / sizeof(uint32_t))
#define INODE_BITMAP_MAX_SIZE 32768u
#define COS_MAGIC 0x5A4C534Au
#define PART_TYPE_COS 0x7Fu
#define MAX_PATH_LEN 1024u
#define MAX_COS_NAME 27u

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint32_t block_size;
    uint64_t total_blocks;
    uint32_t inode_count;
    uint32_t bitmap_start;
    uint32_t inode_start;
    uint32_t data_start;
} superblock_t;

typedef struct __attribute__((packed)) {
    uint32_t size;
    uint32_t direct[INODE_DIRECT];
    uint32_t single_indirect;
    uint32_t double_indirect;
    uint32_t triple_indirect;
    uint8_t type;
    char main_tag[12];
    char tags[3][12];
    uint8_t unused[15];
} inode_t;

typedef struct __attribute__((packed)) {
    uint32_t inode;
    char name[28];
} dirent_t;

typedef struct {
    FILE *image;
    uint64_t image_sectors;
    uint64_t part_start;
    uint64_t part_sectors;
    superblock_t sb;
    uint32_t block_bitmap_sectors;
    uint32_t inode_bitmap_sectors;
    uint32_t inode_table_blocks;
    uint8_t *block_bitmap;
    uint8_t *inode_bitmap;
    int dirty_block_bitmap;
    int dirty_inode_bitmap;
} fs_t;

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int sector_io(fs_t *fs, uint64_t lba, void *buffer, int write) {
    uint64_t absolute = fs->part_start + lba;
    if (lba >= fs->part_sectors || absolute > (uint64_t)INT64_MAX / SECTOR_SIZE)
        return -1;
    if (fseeko(fs->image, (off_t)(absolute * SECTOR_SIZE), SEEK_SET) != 0)
        return -1;
    if (write) {
        if (fwrite(buffer, 1, SECTOR_SIZE, fs->image) != SECTOR_SIZE) return -1;
    } else if (fread(buffer, 1, SECTOR_SIZE, fs->image) != SECTOR_SIZE) {
        return -1;
    }
    return 0;
}

static int block_valid(const fs_t *fs, uint32_t block) {
    return block != 0 && (uint64_t)block < fs->sb.total_blocks;
}

static int read_inode(fs_t *fs, uint32_t index, inode_t *inode) {
    if (index >= fs->sb.inode_count) return -1;
    uint8_t sector[SECTOR_SIZE];
    uint32_t lba = fs->sb.inode_start + index / 4;
    uint32_t offset = (index % 4) * INODE_SIZE;
    if (sector_io(fs, lba, sector, 0) != 0) return -1;
    memcpy(inode, sector + offset, sizeof(*inode));
    return 0;
}

static int write_inode(fs_t *fs, uint32_t index, const inode_t *inode) {
    if (index >= fs->sb.inode_count) return -1;
    uint8_t sector[SECTOR_SIZE];
    uint32_t lba = fs->sb.inode_start + index / 4;
    uint32_t offset = (index % 4) * INODE_SIZE;
    if (sector_io(fs, lba, sector, 0) != 0) return -1;
    memcpy(sector + offset, inode, sizeof(*inode));
    return sector_io(fs, lba, sector, 1);
}

static int flush_bitmaps(fs_t *fs) {
    uint8_t sector[SECTOR_SIZE];
    if (fs->dirty_block_bitmap) {
        for (uint32_t i = 0; i < fs->block_bitmap_sectors; i++) {
            memcpy(sector, fs->block_bitmap + (size_t)i * SECTOR_SIZE, SECTOR_SIZE);
            if (sector_io(fs, fs->sb.bitmap_start + i, sector, 1) != 0) return -1;
        }
        fs->dirty_block_bitmap = 0;
    }
    if (fs->dirty_inode_bitmap) {
        uint32_t start = fs->sb.bitmap_start + fs->block_bitmap_sectors;
        for (uint32_t i = 0; i < fs->inode_bitmap_sectors; i++) {
            memcpy(sector, fs->inode_bitmap + (size_t)i * SECTOR_SIZE, SECTOR_SIZE);
            if (sector_io(fs, start + i, sector, 1) != 0) return -1;
        }
        fs->dirty_inode_bitmap = 0;
    }
    return fflush(fs->image) == 0 ? 0 : -1;
}

static int load_fs(fs_t *fs) {
    uint8_t sector[SECTOR_SIZE];
    if (sector_io(fs, 0, sector, 0) != 0) return -1;
    memcpy(&fs->sb, sector, sizeof(fs->sb));
    if (fs->sb.magic != COS_MAGIC || fs->sb.block_size != SECTOR_SIZE ||
        fs->sb.total_blocks == 0 || fs->sb.total_blocks > fs->part_sectors ||
        fs->sb.total_blocks > UINT32_MAX || fs->sb.inode_count == 0 ||
        fs->sb.inode_count > INODE_BITMAP_MAX_SIZE * 8u ||
        fs->sb.bitmap_start == 0) return -1;

    uint64_t block_bytes = (fs->sb.total_blocks + 7) / 8;
    uint64_t inode_bytes = ((uint64_t)fs->sb.inode_count + 7) / 8;
    fs->block_bitmap_sectors = (uint32_t)((block_bytes + SECTOR_SIZE - 1) / SECTOR_SIZE);
    fs->inode_bitmap_sectors = (uint32_t)((inode_bytes + SECTOR_SIZE - 1) / SECTOR_SIZE);
    fs->inode_table_blocks = (uint32_t)(((uint64_t)fs->sb.inode_count * INODE_SIZE + SECTOR_SIZE - 1) / SECTOR_SIZE);
    uint64_t expected_inode = (uint64_t)fs->sb.bitmap_start + fs->block_bitmap_sectors + fs->inode_bitmap_sectors;
    uint64_t expected_data = expected_inode + fs->inode_table_blocks;
    if (expected_data > fs->sb.total_blocks || fs->sb.inode_start != expected_inode ||
        fs->sb.data_start != expected_data) return -1;

    size_t bitmap_bytes = (size_t)fs->block_bitmap_sectors * SECTOR_SIZE;
    size_t inode_bytes_rounded = (size_t)fs->inode_bitmap_sectors * SECTOR_SIZE;
    fs->block_bitmap = (uint8_t *)malloc(bitmap_bytes);
    fs->inode_bitmap = (uint8_t *)malloc(inode_bytes_rounded);
    if (!fs->block_bitmap || !fs->inode_bitmap) return -1;
    for (uint32_t i = 0; i < fs->block_bitmap_sectors; i++) {
        if (sector_io(fs, fs->sb.bitmap_start + i, fs->block_bitmap + (size_t)i * SECTOR_SIZE, 0) != 0)
            return -1;
    }
    uint32_t inode_map_start = fs->sb.bitmap_start + fs->block_bitmap_sectors;
    for (uint32_t i = 0; i < fs->inode_bitmap_sectors; i++) {
        if (sector_io(fs, inode_map_start + i, fs->inode_bitmap + (size_t)i * SECTOR_SIZE, 0) != 0)
            return -1;
    }
    inode_t root;
    return read_inode(fs, 0, &root) == 0 && root.type == 2 ? 0 : -1;
}

static uint32_t alloc_block(fs_t *fs) {
    for (uint32_t i = fs->sb.data_start; i < fs->sb.total_blocks; i++) {
        uint8_t mask = (uint8_t)(1u << (i % 8));
        if (!(fs->block_bitmap[i / 8] & mask)) {
            fs->block_bitmap[i / 8] |= mask;
            fs->dirty_block_bitmap = 1;
            return i;
        }
    }
    return 0;
}

static void free_block(fs_t *fs, uint32_t block) {
    if (block_valid(fs, block)) {
        fs->block_bitmap[block / 8] &= (uint8_t)~(1u << (block % 8));
        fs->dirty_block_bitmap = 1;
    }
}

static int alloc_inode(fs_t *fs, uint32_t *index) {
    for (uint32_t i = 1; i < fs->sb.inode_count; i++) {
        uint8_t mask = (uint8_t)(1u << (i % 8));
        if (!(fs->inode_bitmap[i / 8] & mask)) {
            fs->inode_bitmap[i / 8] |= mask;
            fs->dirty_inode_bitmap = 1;
            *index = i;
            return 0;
        }
    }
    return -1;
}

static void free_inode(fs_t *fs, uint32_t index) {
    if (index > 0 && index < fs->sb.inode_count) {
        fs->inode_bitmap[index / 8] &= (uint8_t)~(1u << (index % 8));
        fs->dirty_inode_bitmap = 1;
    }
}

static int map_block(fs_t *fs, uint32_t inode_index, inode_t *node,
                     uint32_t logical, int allocate, uint32_t *result) {
    uint32_t ptrs[PTRS_PER_BLOCK];
    if (logical < INODE_DIRECT) {
        if (!node->direct[logical] && allocate) {
            node->direct[logical] = alloc_block(fs);
            if (!node->direct[logical] || write_inode(fs, inode_index, node) != 0) return -1;
        }
        *result = node->direct[logical];
        return *result && !block_valid(fs, *result) ? -1 : 0;
    }
    logical -= INODE_DIRECT;
    if (logical < PTRS_PER_BLOCK) {
        uint32_t indirect = node->single_indirect;
        if (!indirect && allocate) {
            indirect = alloc_block(fs);
            if (!indirect) return -1;
            node->single_indirect = indirect;
            memset(ptrs, 0, sizeof(ptrs));
            if (sector_io(fs, indirect, ptrs, 1) != 0 || write_inode(fs, inode_index, node) != 0) return -1;
        }
        if (!indirect) { *result = 0; return 0; }
        if (!block_valid(fs, indirect) || sector_io(fs, indirect, ptrs, 0) != 0) return -1;
        if (!ptrs[logical] && allocate) {
            ptrs[logical] = alloc_block(fs);
            if (!ptrs[logical] || sector_io(fs, indirect, ptrs, 1) != 0) return -1;
        }
        *result = ptrs[logical];
        return *result && !block_valid(fs, *result) ? -1 : 0;
    }
    logical -= PTRS_PER_BLOCK;
    if (logical < PTRS_PER_BLOCK * PTRS_PER_BLOCK) {
        uint32_t root = node->double_indirect;
        uint32_t first = logical / PTRS_PER_BLOCK;
        uint32_t second = logical % PTRS_PER_BLOCK;
        if (!root && allocate) {
            root = alloc_block(fs);
            if (!root) return -1;
            node->double_indirect = root;
            memset(ptrs, 0, sizeof(ptrs));
            if (sector_io(fs, root, ptrs, 1) != 0 || write_inode(fs, inode_index, node) != 0) return -1;
        }
        if (!root) { *result = 0; return 0; }
        if (!block_valid(fs, root) || sector_io(fs, root, ptrs, 0) != 0) return -1;
        uint32_t child = ptrs[first];
        if (!child && allocate) {
            child = alloc_block(fs);
            if (!child) return -1;
            uint32_t zeros[PTRS_PER_BLOCK] = {0};
            if (sector_io(fs, child, zeros, 1) != 0) return -1;
            ptrs[first] = child;
            if (sector_io(fs, root, ptrs, 1) != 0) return -1;
        }
        if (!child) { *result = 0; return 0; }
        if (!block_valid(fs, child) || sector_io(fs, child, ptrs, 0) != 0) return -1;
        if (!ptrs[second] && allocate) {
            ptrs[second] = alloc_block(fs);
            if (!ptrs[second] || sector_io(fs, child, ptrs, 1) != 0) return -1;
        }
        *result = ptrs[second];
        return *result && !block_valid(fs, *result) ? -1 : 0;
    }
    logical -= PTRS_PER_BLOCK * PTRS_PER_BLOCK;
    if (logical < PTRS_PER_BLOCK * PTRS_PER_BLOCK * PTRS_PER_BLOCK) {
        uint32_t root = node->triple_indirect;
        uint32_t first = logical / (PTRS_PER_BLOCK * PTRS_PER_BLOCK);
        uint32_t second = (logical / PTRS_PER_BLOCK) % PTRS_PER_BLOCK;
        uint32_t third = logical % PTRS_PER_BLOCK;
        if (!root && allocate) {
            root = alloc_block(fs);
            if (!root) return -1;
            node->triple_indirect = root;
            memset(ptrs, 0, sizeof(ptrs));
            if (sector_io(fs, root, ptrs, 1) != 0 || write_inode(fs, inode_index, node) != 0) return -1;
        }
        if (!root) { *result = 0; return 0; }
        if (!block_valid(fs, root) || sector_io(fs, root, ptrs, 0) != 0) return -1;
        uint32_t middle = ptrs[first];
        if (!middle && allocate) {
            middle = alloc_block(fs);
            if (!middle) return -1;
            uint32_t zeros[PTRS_PER_BLOCK] = {0};
            if (sector_io(fs, middle, zeros, 1) != 0) return -1;
            ptrs[first] = middle;
            if (sector_io(fs, root, ptrs, 1) != 0) return -1;
        }
        if (!middle) { *result = 0; return 0; }
        if (!block_valid(fs, middle) || sector_io(fs, middle, ptrs, 0) != 0) return -1;
        uint32_t leaf = ptrs[second];
        if (!leaf && allocate) {
            leaf = alloc_block(fs);
            if (!leaf) return -1;
            uint32_t zeros[PTRS_PER_BLOCK] = {0};
            if (sector_io(fs, leaf, zeros, 1) != 0) return -1;
            ptrs[second] = leaf;
            if (sector_io(fs, middle, ptrs, 1) != 0) return -1;
        }
        if (!leaf) { *result = 0; return 0; }
        if (!block_valid(fs, leaf) || sector_io(fs, leaf, ptrs, 0) != 0) return -1;
        if (!ptrs[third] && allocate) {
            ptrs[third] = alloc_block(fs);
            if (!ptrs[third] || sector_io(fs, leaf, ptrs, 1) != 0) return -1;
        }
        *result = ptrs[third];
        return *result && !block_valid(fs, *result) ? -1 : 0;
    }
    return -1;
}

static int file_read(fs_t *fs, uint32_t index, inode_t *node, uint64_t offset,
                     uint8_t *buffer, size_t count) {
    if (offset >= node->size) return 0;
    if (count > node->size - offset) count = (size_t)(node->size - offset);
    size_t done = 0;
    uint8_t sector[SECTOR_SIZE];
    while (done < count) {
        uint64_t pos = offset + done;
        uint32_t block;
        size_t within = (size_t)(pos % SECTOR_SIZE);
        size_t chunk = SECTOR_SIZE - within;
        if (chunk > count - done) chunk = count - done;
        if (map_block(fs, index, node, (uint32_t)(pos / SECTOR_SIZE), 0, &block) != 0) return -1;
        if (!block) memset(sector, 0, sizeof(sector));
        else if (sector_io(fs, block, sector, 0) != 0) return -1;
        memcpy(buffer + done, sector + within, chunk);
        done += chunk;
    }
    return (int)done;
}

static int file_write(fs_t *fs, uint32_t index, inode_t *node, uint64_t offset,
                      const uint8_t *buffer, size_t count) {
    if (offset + count > UINT32_MAX) return -1;
    size_t done = 0;
    uint8_t sector[SECTOR_SIZE];
    while (done < count) {
        uint64_t pos = offset + done;
        uint32_t block;
        size_t within = (size_t)(pos % SECTOR_SIZE);
        size_t chunk = SECTOR_SIZE - within;
        if (chunk > count - done) chunk = count - done;
        if (map_block(fs, index, node, (uint32_t)(pos / SECTOR_SIZE), 1, &block) != 0 || !block)
            return -1;
        if (within != 0 || chunk != SECTOR_SIZE) {
            if (sector_io(fs, block, sector, 0) != 0) return -1;
        }
        memcpy(sector + within, buffer + done, chunk);
        if (sector_io(fs, block, sector, 1) != 0) return -1;
        done += chunk;
    }
    if (offset + count > node->size) {
        node->size = (uint32_t)(offset + count);
        if (write_inode(fs, index, node) != 0) return -1;
    }
    return (int)done;
}

static int lookup_child(fs_t *fs, uint32_t dir_index, const char *name, uint32_t *child) {
    inode_t dir;
    if (read_inode(fs, dir_index, &dir) != 0 || dir.type != 2) return -1;
    uint8_t sector[SECTOR_SIZE];
    for (uint32_t b = 0; b < INODE_DIRECT; b++) {
        if (!dir.direct[b]) continue;
        if (!block_valid(fs, dir.direct[b]) || sector_io(fs, dir.direct[b], sector, 0) != 0) return -1;
        dirent_t *entries = (dirent_t *)sector;
        for (size_t i = 0; i < SECTOR_SIZE / sizeof(dirent_t); i++) {
            if (entries[i].inode && entries[i].inode < fs->sb.inode_count &&
                strncmp(entries[i].name, name, sizeof(entries[i].name)) == 0) {
                *child = entries[i].inode;
                return 0;
            }
        }
    }
    return 1;
}

static int find_path(fs_t *fs, const char *path, uint32_t *index) {
    char copy[MAX_PATH_LEN];
    size_t length = strlen(path);
    if (length >= sizeof(copy)) return -1;
    memcpy(copy, path, length + 1);
    uint32_t current = 0;
    char *p = copy;
    while (*p == '/') p++;
    while (*p) {
        char *slash = strchr(p, '/');
        if (slash) *slash = '\0';
        if (!*p || strlen(p) > MAX_COS_NAME || strcmp(p, ".") == 0 || strcmp(p, "..") == 0)
            return -1;
        uint32_t next;
        if (lookup_child(fs, current, p, &next) != 0) return -1;
        current = next;
        inode_t node;
        if (read_inode(fs, current, &node) != 0) return -1;
        if (slash && node.type != 2) return -1;
        if (!slash) break;
        p = slash + 1;
        while (*p == '/') p++;
    }
    *index = current;
    return 0;
}

static int split_parent(fs_t *fs, const char *path, uint32_t *parent, char name[28]) {
    char copy[MAX_PATH_LEN];
    size_t length = strlen(path);
    if (length == 0 || length >= sizeof(copy)) return -1;
    memcpy(copy, path, length + 1);
    while (length > 1 && copy[length - 1] == '/') copy[--length] = '\0';
    char *slash = strrchr(copy, '/');
    char *leaf = slash ? slash + 1 : copy;
    if (!*leaf || strlen(leaf) > MAX_COS_NAME || strcmp(leaf, ".") == 0 || strcmp(leaf, "..") == 0)
        return -1;
    strcpy(name, leaf);
    if (!slash) return (*parent = 0), 0;
    if (slash == copy) return (*parent = 0), 0;
    *slash = '\0';
    return find_path(fs, copy, parent);
}

static int add_entry(fs_t *fs, uint32_t parent_index, const char *name, uint32_t child_index) {
    inode_t parent;
    if (read_inode(fs, parent_index, &parent) != 0 || parent.type != 2) return -1;
    if (strlen(name) > MAX_COS_NAME) return -1;
    uint8_t sector[SECTOR_SIZE];
    for (uint32_t b = 0; b < INODE_DIRECT; b++) {
        if (!parent.direct[b]) {
            parent.direct[b] = alloc_block(fs);
            if (!parent.direct[b]) return -1;
            memset(sector, 0, sizeof(sector));
            if (sector_io(fs, parent.direct[b], sector, 1) != 0 || write_inode(fs, parent_index, &parent) != 0)
                return -1;
        } else if (sector_io(fs, parent.direct[b], sector, 0) != 0) {
            return -1;
        }
        dirent_t *entries = (dirent_t *)sector;
        for (size_t i = 0; i < SECTOR_SIZE / sizeof(dirent_t); i++) {
            if (entries[i].inode == 0) {
                memset(&entries[i], 0, sizeof(entries[i]));
                entries[i].inode = child_index;
                memcpy(entries[i].name, name, strlen(name));
                return sector_io(fs, parent.direct[b], sector, 1);
            }
        }
    }
    return -1;
}

static int create_node(fs_t *fs, uint32_t parent, const char *name, uint8_t type, uint32_t *created) {
    uint32_t ignored;
    if (!*name || strlen(name) > MAX_COS_NAME || lookup_child(fs, parent, name, &ignored) == 0)
        return -1;
    uint32_t index = 0;
    if (alloc_inode(fs, &index) != 0) return -1;
    inode_t node;
    memset(&node, 0, sizeof(node));
    node.type = type;
    if (type == 1) {
        memcpy(node.main_tag, "normal", 6);
        memcpy(node.tags[0], "normal", 6);
    }
    node.direct[0] = alloc_block(fs);
    if (!node.direct[0] || write_inode(fs, index, &node) != 0) {
        free_inode(fs, index);
        return -1;
    }
    uint8_t zero[SECTOR_SIZE] = {0};
    if (sector_io(fs, node.direct[0], zero, 1) != 0 || add_entry(fs, parent, name, index) != 0) {
        free_block(fs, node.direct[0]);
        free_inode(fs, index);
        return -1;
    }
    if (created) *created = index;
    return 0;
}

static int resolve_parent(fs_t *fs, const char *path, uint32_t *parent, char name[28]) {
    if (split_parent(fs, path, parent, name) != 0) return -1;
    inode_t node;
    return read_inode(fs, *parent, &node) == 0 && node.type == 2 ? 0 : -1;
}

static int cmd_list(fs_t *fs, const char *path) {
    uint32_t index;
    inode_t dir;
    if (find_path(fs, path, &index) != 0 || read_inode(fs, index, &dir) != 0 || dir.type != 2) {
        fprintf(stderr, "cosfs: not a directory: %s\n", path);
        return 1;
    }
    uint8_t sector[SECTOR_SIZE];
    for (uint32_t b = 0; b < INODE_DIRECT; b++) {
        if (!dir.direct[b]) continue;
        if (!block_valid(fs, dir.direct[b]) || sector_io(fs, dir.direct[b], sector, 0) != 0) return 1;
        dirent_t *entries = (dirent_t *)sector;
        for (size_t i = 0; i < SECTOR_SIZE / sizeof(dirent_t); i++) {
            if (!entries[i].inode || entries[i].inode >= fs->sb.inode_count) continue;
            inode_t child;
            if (read_inode(fs, entries[i].inode, &child) != 0) return 1;
            printf("%c %10" PRIu32 "  %.*s\n", child.type == 2 ? 'd' : '-', child.size,
                   (int)sizeof(entries[i].name), entries[i].name);
        }
    }
    return 0;
}

static int cmd_mkdir(fs_t *fs, const char *path) {
    uint32_t parent;
    char name[28];
    if (resolve_parent(fs, path, &parent, name) != 0 || create_node(fs, parent, name, 2, NULL) != 0) {
        fprintf(stderr, "cosfs: cannot create directory: %s\n", path);
        return 1;
    }
    return 0;
}

static const char *host_basename(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static int cmd_put(fs_t *fs, const char *host, const char *disk_path) {
    const char *target = disk_path ? disk_path : host_basename(host);
    struct stat st;
    if (stat(host, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || (uint64_t)st.st_size > UINT32_MAX) {
        fprintf(stderr, "cosfs: input must be a regular file no larger than 4 GiB: %s\n", host);
        return 1;
    }
    FILE *input = fopen(host, "rb");
    if (!input) { perror(host); return 1; }
    uint32_t parent;
    char name[28];
    uint32_t index;
    if (resolve_parent(fs, target, &parent, name) != 0 ||
        create_node(fs, parent, name, 1, &index) != 0) {
        fprintf(stderr, "cosfs: cannot create COS file: %s\n", target);
        fclose(input);
        return 1;
    }
    inode_t node;
    if (read_inode(fs, index, &node) != 0) { fclose(input); return 1; }
    uint8_t buffer[64 * 1024];
    uint64_t offset = 0;
    size_t count;
    int failed = 0;
    while ((count = fread(buffer, 1, sizeof(buffer), input)) != 0) {
        if (file_write(fs, index, &node, offset, buffer, count) != (int)count) { failed = 1; break; }
        offset += count;
    }
    if (ferror(input)) failed = 1;
    if (fclose(input) != 0) failed = 1;
    if (failed) {
        fprintf(stderr, "cosfs: upload failed; remove the incomplete file with rm %s\n", target);
        return 1;
    }
    printf("uploaded %s (%" PRIu64 " bytes)\n", target, offset);
    return 0;
}

static int cmd_get(fs_t *fs, const char *disk_path, const char *host) {
    uint32_t index;
    inode_t node;
    if (find_path(fs, disk_path, &index) != 0 || read_inode(fs, index, &node) != 0 || node.type != 1) {
        fprintf(stderr, "cosfs: not a file: %s\n", disk_path);
        return 1;
    }
    FILE *output = fopen(host, "wb");
    if (!output) { perror(host); return 1; }
    uint8_t buffer[64 * 1024];
    uint64_t offset = 0;
    int failed = 0;
    while (offset < node.size) {
        size_t count = node.size - offset > sizeof(buffer) ? sizeof(buffer) : (size_t)(node.size - offset);
        int got = file_read(fs, index, &node, offset, buffer, count);
        if (got != (int)count || fwrite(buffer, 1, count, output) != count) { failed = 1; break; }
        offset += count;
    }
    if (fclose(output) != 0) failed = 1;
    if (failed) { fprintf(stderr, "cosfs: download failed: %s\n", disk_path); return 1; }
    printf("downloaded %s (%" PRIu64 " bytes) to %s\n", disk_path, offset, host);
    return 0;
}

static int free_tree(fs_t *fs, uint32_t block, unsigned depth) {
    if (!block) return 0;
    if (!block_valid(fs, block)) return -1;
    if (depth) {
        uint32_t ptrs[PTRS_PER_BLOCK];
        if (sector_io(fs, block, ptrs, 0) != 0) return -1;
        for (size_t i = 0; i < PTRS_PER_BLOCK; i++) {
            if (ptrs[i] && free_tree(fs, ptrs[i], depth - 1) != 0) return -1;
        }
    }
    free_block(fs, block);
    return 0;
}

static int remove_entry(fs_t *fs, uint32_t parent_index, const char *name, uint32_t child_index) {
    inode_t parent;
    if (read_inode(fs, parent_index, &parent) != 0) return -1;
    uint8_t sector[SECTOR_SIZE];
    for (uint32_t b = 0; b < INODE_DIRECT; b++) {
        if (!parent.direct[b]) continue;
        if (sector_io(fs, parent.direct[b], sector, 0) != 0) return -1;
        dirent_t *entries = (dirent_t *)sector;
        for (size_t i = 0; i < SECTOR_SIZE / sizeof(dirent_t); i++) {
            if (entries[i].inode == child_index && strncmp(entries[i].name, name, sizeof(entries[i].name)) == 0) {
                memset(&entries[i], 0, sizeof(entries[i]));
                return sector_io(fs, parent.direct[b], sector, 1);
            }
        }
    }
    return -1;
}

static int cmd_rm(fs_t *fs, const char *path) {
    uint32_t parent, index;
    char name[28];
    inode_t node;
    if (resolve_parent(fs, path, &parent, name) != 0 || lookup_child(fs, parent, name, &index) != 0 ||
        index == 0 || read_inode(fs, index, &node) != 0) {
        fprintf(stderr, "cosfs: no such entry: %s\n", path);
        return 1;
    }
    if (node.type == 2) {
        uint8_t sector[SECTOR_SIZE];
        for (uint32_t b = 0; b < INODE_DIRECT; b++) {
            if (!node.direct[b]) continue;
            if (sector_io(fs, node.direct[b], sector, 0) != 0) return 1;
            dirent_t *entries = (dirent_t *)sector;
            for (size_t i = 0; i < SECTOR_SIZE / sizeof(dirent_t); i++) {
                if (entries[i].inode) {
                    fprintf(stderr, "cosfs: directory is not empty: %s\n", path);
                    return 1;
                }
            }
        }
    }
    if (remove_entry(fs, parent, name, index) != 0) return 1;
    for (size_t i = 0; i < INODE_DIRECT; i++) free_block(fs, node.direct[i]);
    if (free_tree(fs, node.single_indirect, 1) != 0 ||
        free_tree(fs, node.double_indirect, 2) != 0 ||
        free_tree(fs, node.triple_indirect, 3) != 0) return 1;
    free_inode(fs, index);
    return 0;
}

static int format_fs(fs_t *fs) {
    memset(&fs->sb, 0, sizeof(fs->sb));
    fs->sb.magic = COS_MAGIC;
    fs->sb.block_size = SECTOR_SIZE;
    fs->sb.total_blocks = fs->part_sectors > UINT32_MAX ? UINT32_MAX : fs->part_sectors;
    fs->sb.inode_count = (uint32_t)(fs->sb.total_blocks / 4);
    if (fs->sb.inode_count > INODE_BITMAP_MAX_SIZE * 8u)
        fs->sb.inode_count = INODE_BITMAP_MAX_SIZE * 8u;
    fs->sb.inode_count = (fs->sb.inode_count + 7u) & ~7u;
    if (!fs->sb.inode_count) fs->sb.inode_count = 8;
    fs->sb.bitmap_start = 1;
    fs->block_bitmap_sectors = (uint32_t)(((fs->sb.total_blocks + 7) / 8 + SECTOR_SIZE - 1) / SECTOR_SIZE);
    fs->inode_bitmap_sectors = (fs->sb.inode_count / 8 + SECTOR_SIZE - 1) / SECTOR_SIZE;
    fs->inode_table_blocks = (fs->sb.inode_count * INODE_SIZE + SECTOR_SIZE - 1) / SECTOR_SIZE;
    fs->sb.inode_start = fs->sb.bitmap_start + fs->block_bitmap_sectors + fs->inode_bitmap_sectors;
    fs->sb.data_start = fs->sb.inode_start + fs->inode_table_blocks;
    if (fs->sb.total_blocks <= fs->sb.data_start) return -1;

    size_t block_bytes = (size_t)fs->block_bitmap_sectors * SECTOR_SIZE;
    size_t inode_bytes = (size_t)fs->inode_bitmap_sectors * SECTOR_SIZE;
    fs->block_bitmap = (uint8_t *)calloc(1, block_bytes);
    fs->inode_bitmap = (uint8_t *)calloc(1, inode_bytes);
    if (!fs->block_bitmap || !fs->inode_bitmap) return -1;
    fs->dirty_block_bitmap = 1;
    fs->dirty_inode_bitmap = 1;
    for (uint32_t i = 0; i < fs->sb.data_start; i++)
        fs->block_bitmap[i / 8] |= (uint8_t)(1u << (i % 8));
    fs->inode_bitmap[0] = 1;

    uint8_t blank[SECTOR_SIZE] = {0};
    memcpy(blank, &fs->sb, sizeof(fs->sb));
    if (sector_io(fs, 0, blank, 1) != 0) return -1;
    for (uint32_t i = 0; i < fs->inode_table_blocks; i++) {
        memset(blank, 0, sizeof(blank));
        if (sector_io(fs, fs->sb.inode_start + i, blank, 1) != 0) return -1;
    }
    inode_t root;
    memset(&root, 0, sizeof(root));
    root.type = 2;
    root.direct[0] = alloc_block(fs);
    if (!root.direct[0] || write_inode(fs, 0, &root) != 0) return -1;
    memset(blank, 0, sizeof(blank));
    if (sector_io(fs, root.direct[0], blank, 1) != 0) return -1;
    if (flush_bitmaps(fs) != 0) return -1;

    static const char *defaults[] = {"user", "data", "mount", "lock", "cosfiles"};
    for (size_t i = 0; i < sizeof(defaults) / sizeof(defaults[0]); i++) {
        if (create_node(fs, 0, defaults[i], 2, NULL) != 0) return -1;
    }
    return flush_bitmaps(fs);
}

static int valid_cos_at(FILE *image, uint64_t image_sectors, uint64_t start, uint64_t sectors) {
    uint8_t sector[SECTOR_SIZE];
    if (!sectors || start >= image_sectors || sectors > image_sectors - start ||
        fseeko(image, (off_t)(start * SECTOR_SIZE), SEEK_SET) != 0 ||
        fread(sector, 1, sizeof(sector), image) != sizeof(sector)) return 0;
    superblock_t sb;
    memcpy(&sb, sector, sizeof(sb));
    return sb.magic == COS_MAGIC && sb.block_size == SECTOR_SIZE && sb.total_blocks <= sectors;
}

static int find_partition(FILE *image, uint64_t image_sectors, int wanted,
                          uint64_t *start, uint64_t *sectors) {
    uint8_t mbr[SECTOR_SIZE];
    if (fseeko(image, 0, SEEK_SET) != 0 || fread(mbr, 1, sizeof(mbr), image) != sizeof(mbr) ||
        mbr[510] != 0x55 || mbr[511] != 0xAA) return -1;
    for (int i = 0; i < 4; i++) {
        const uint8_t *entry = mbr + 446 + i * 16;
        uint32_t first = rd32(entry + 8);
        uint32_t count = rd32(entry + 12);
        if (entry[4] != PART_TYPE_COS || !count || first >= image_sectors || count > image_sectors - first)
            continue;
        if ((wanted >= 0 && i != wanted) ||
            (wanted == -1 && !valid_cos_at(image, image_sectors, first, count)))
            continue;
        *start = first;
        *sectors = count;
        return i;
    }
    return -1;
}

static void usage(FILE *out) {
    fprintf(out,
        "Usage: cosfs [-p PARTITION_1_TO_4] IMAGE COMMAND [ARGS]\n"
        "Commands:\n"
        "  format --yes              Format image/partition as COS (destructive)\n"
        "  ls [COS_PATH]             List a directory (default /)\n"
        "  put HOST_FILE [COS_PATH]  Upload; defaults to the host filename\n"
        "  get COS_PATH [HOST_FILE]  Download; defaults to the filename\n"
        "  rm COS_PATH               Delete a file or empty directory\n"
        "  mkdir COS_PATH            Create a directory\n"
        "Build: cc -std=c11 -O2 -Wall -Wextra tools/cosfs.c -o cosfs\n");
}

int main(int argc, char **argv) {
    int partition = -1;
    int arg = 1;
    if (arg < argc && strcmp(argv[arg], "-p") == 0) {
        if (arg + 1 >= argc) { usage(stderr); return 2; }
        char *end = NULL;
        long n = strtol(argv[arg + 1], &end, 10);
        if (!end || *end || n < 1 || n > 4) { usage(stderr); return 2; }
        partition = (int)n - 1;
        arg += 2;
    }
    if (argc - arg < 2) { usage(stderr); return 2; }
    const char *image_path = argv[arg++];
    const char *command = argv[arg++];
    int formatting = strcmp(command, "format") == 0;
    int yes = arg < argc && strcmp(argv[arg], "--yes") == 0;
    if (formatting && yes) arg++;
    if (formatting && !yes) {
        fprintf(stderr, "cosfs: formatting destroys all data; pass --yes to confirm\n");
        return 2;
    }

    FILE *image = fopen(image_path, formatting ? "r+b" : "r+b");
    if (!image) { perror(image_path); return 1; }
    struct stat st;
    if (fstat(fileno(image), &st) != 0 || st.st_size < (off_t)SECTOR_SIZE) {
        fprintf(stderr, "cosfs: image must be at least 512 bytes\n");
        fclose(image);
        return 1;
    }
    uint64_t image_sectors = (uint64_t)st.st_size / SECTOR_SIZE;
    uint64_t start = 0, sectors = image_sectors;
    if (partition >= 0) {
        if (find_partition(image, image_sectors, partition, &start, &sectors) < 0) {
            fprintf(stderr, "cosfs: COS partition %d not found\n", partition + 1);
            fclose(image);
            return 1;
        }
    } else if (!valid_cos_at(image, image_sectors, 0, image_sectors)) {
        find_partition(image, image_sectors, formatting ? -2 : -1, &start, &sectors);
        if (!formatting && start == 0 && !valid_cos_at(image, image_sectors, 0, image_sectors)) {
            fprintf(stderr, "cosfs: no COS filesystem found (use -p N for a COS partition)\n");
            fclose(image);
            return 1;
        }
    }

    fs_t fs;
    memset(&fs, 0, sizeof(fs));
    fs.image = image;
    fs.image_sectors = image_sectors;
    fs.part_start = start;
    fs.part_sectors = sectors;
    int result = 0;
    if (formatting) {
        if (format_fs(&fs) != 0) {
            fprintf(stderr, "cosfs: format failed (image may be too small or I/O failed)\n");
            result = 1;
        } else {
            printf("formatted %s (%" PRIu64 " sectors)\n", image_path, fs.sb.total_blocks);
        }
    } else if (load_fs(&fs) != 0) {
        fprintf(stderr, "cosfs: invalid or unsupported COS filesystem\n");
        result = 1;
    } else if (strcmp(command, "ls") == 0) {
        if (arg < argc && arg + 1 != argc) { usage(stderr); result = 2; }
        else result = cmd_list(&fs, arg < argc ? argv[arg] : "/");
    } else if (strcmp(command, "mkdir") == 0) {
        if (arg + 1 != argc) { usage(stderr); result = 2; }
        else result = cmd_mkdir(&fs, argv[arg]);
    } else if (strcmp(command, "put") == 0) {
        if (argc - arg < 1 || argc - arg > 2) { usage(stderr); result = 2; }
        else result = cmd_put(&fs, argv[arg], argc - arg == 2 ? argv[arg + 1] : NULL);
    } else if (strcmp(command, "get") == 0) {
        if (argc - arg < 1 || argc - arg > 2) { usage(stderr); result = 2; }
        else result = cmd_get(&fs, argv[arg], argc - arg == 2 ? argv[arg + 1] : host_basename(argv[arg]));
    } else if (strcmp(command, "rm") == 0) {
        if (arg + 1 != argc) { usage(stderr); result = 2; }
        else result = cmd_rm(&fs, argv[arg]);
    } else {
        usage(stderr);
        result = 2;
    }
    if (!formatting && flush_bitmaps(&fs) != 0) {
        fprintf(stderr, "cosfs: failed to flush filesystem metadata\n");
        result = 1;
    }
    free(fs.block_bitmap);
    free(fs.inode_bitmap);
    if (fclose(image) != 0 && result == 0) result = 1;
    return result;
}