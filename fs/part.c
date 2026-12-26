#include "part.h"
#include "fs.h"
#include "string.h"

#define MBR_SIG_OFF   510
#define MBR_TABLE_OFF 446
#define MBR_ENTRY_SZ  16

static uint32_t p_rd32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void p_wr32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

int part_table_read(int drive, part_entry_t out[PART_MAX]) {
    if (drive < 0 || drive >= g_active_drives) return -1;
    fs_device_t* d = &g_drives[drive];
    uint8_t sec[512];

    fs_set_part_base(0);
    select_drive(d->ata_base, d->is_slave);
    block_read(0, sec);
    int has_sig = (sec[MBR_SIG_OFF] == 0x55 && sec[MBR_SIG_OFF + 1] == 0xAA);
    for (int i = 0; i < PART_MAX; i++) {
        const uint8_t* e = sec + MBR_TABLE_OFF + MBR_ENTRY_SZ * i;
        uint8_t type = e[4];
        uint32_t start = p_rd32(e + 8);
        uint32_t count = p_rd32(e + 12);
        if (has_sig && type != PART_TYPE_EMPTY && count != 0) {
            out[i].used = 1;
            out[i].type = type;
            out[i].start_lba = start;
            out[i].sector_count = count;
        } else {
            out[i].used = 0;
            out[i].type = 0;
            out[i].start_lba = 0;
            out[i].sector_count = 0;
        }
    }
    return 0;
}

int part_table_write(int drive, const part_entry_t in[PART_MAX]) {
    if (drive < 0 || drive >= g_active_drives) return -1;
    fs_device_t* d = &g_drives[drive];
    uint8_t sec[512];
    fs_set_part_base(0);
    select_drive(d->ata_base, d->is_slave);
    block_read(0, sec);
    for (int i = 0; i < PART_MAX; i++) {
        uint8_t* e = sec + MBR_TABLE_OFF + MBR_ENTRY_SZ * i;
        memset(e, 0, MBR_ENTRY_SZ);
        if (in[i].used) {
            e[0] = 0x00;
            e[4] = in[i].type;
            p_wr32(e + 8, in[i].start_lba);
            p_wr32(e + 12, in[i].sector_count);
        }
    }
    sec[MBR_SIG_OFF] = 0x55;
    sec[MBR_SIG_OFF + 1] = 0xAA;
    select_drive(d->ata_base, d->is_slave);
    block_write(0, sec);
    return 0;
}

static int ranges_overlap(const part_entry_t* a, uint32_t start, uint32_t count) {
    if (!a->used) return 0;
    uint32_t a_end = a->start_lba + a->sector_count;
    uint32_t b_end = start + count;
    return start < a_end && a->start_lba < b_end;
}

int part_create(int drive, int index, uint32_t start_lba, uint32_t sector_count, uint8_t type) {
    if (drive < 0 || drive >= g_active_drives) return -1;
    if (index < 0 || index >= PART_MAX) return -1;
    if (sector_count == 0) return -1;
    if (start_lba < 1) return -1;
    fs_device_t* d = &g_drives[drive];
    if (start_lba > d->total_sectors || sector_count > d->total_sectors - start_lba) return -1;

    part_entry_t table[PART_MAX];
    if (part_table_read(drive, table) != 0) return -1;
    for (int i = 0; i < PART_MAX; i++) {
        if (i == index) continue;
        if (ranges_overlap(&table[i], start_lba, sector_count)) return -2;
    }
    table[index].used = 1;
    table[index].type = type;
    table[index].start_lba = start_lba;
    table[index].sector_count = sector_count;
    return part_table_write(drive, table);
}

int part_delete(int drive, int index) {
    if (index < 0 || index >= PART_MAX) return -1;
    part_entry_t table[PART_MAX];
    if (part_table_read(drive, table) != 0) return -1;
    table[index].used = 0;
    table[index].type = 0;
    table[index].start_lba = 0;
    table[index].sector_count = 0;
    return part_table_write(drive, table);
}

const char* part_type_name(uint8_t type) {
    switch (type) {
        case PART_TYPE_FAT32: return "fat32";
        case PART_TYPE_COS:   return "cos";
        default:              return "unknown";
    }
}

