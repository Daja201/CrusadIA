#ifndef RAMFS_H
#define RAMFS_H

#include <stdint.h>
#include <stddef.h>
#include "vfs.h"

typedef struct ramfs_node ramfs_node_t;

typedef struct {
    ramfs_node_t* root;
} ramfs_fs_t;

void ramfs_init(ramfs_fs_t* fs);
void ramfs_destroy(ramfs_fs_t* fs);
int ramfs_lookup(ramfs_fs_t* fs, const char* path, ramfs_node_t** out);
int ramfs_create_dir(ramfs_fs_t* fs, const char* path);
int ramfs_create_file(ramfs_fs_t* fs, const char* path);
int ramfs_remove(ramfs_fs_t* fs, const char* path);
int ramfs_truncate(ramfs_fs_t* fs, const char* path);
uint32_t ramfs_read(ramfs_fs_t* fs, ramfs_node_t* node, uint32_t offset, uint32_t size, uint8_t* buffer);
int ramfs_write(ramfs_fs_t* fs, ramfs_node_t* node, uint32_t offset, const uint8_t* data, uint32_t len);
int ramfs_readdir(ramfs_fs_t* fs, const char* path, vfs_dirent_t* out, int max);
const char* ramfs_child(ramfs_fs_t* fs, const char* path, int index);
uint32_t ramfs_node_size(ramfs_node_t* node);
int ramfs_node_is_dir(ramfs_node_t* node);
uint32_t ramfs_node_id(ramfs_node_t* node);

#endif