#ifndef PART_H
#define PART_H
#include <stdint.h>

#define PART_TYPE_EMPTY 0x00
#define PART_TYPE_FAT32 0x0B
#define PART_TYPE_COS   0x7F
#define PART_MAX        4

typedef struct {
    uint8_t  used;
    uint8_t  type;
    uint32_t start_lba;
    uint32_t sector_count;
} part_entry_t;

int part_table_read(int drive, part_entry_t out[PART_MAX]);

int part_table_write(int drive, const part_entry_t in[PART_MAX]);

int part_create(int drive, int index, uint32_t start_lba, uint32_t sector_count, uint8_t type);

int part_delete(int drive, int index);

const char* part_type_name(uint8_t type);

#endif

