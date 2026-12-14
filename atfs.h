// SPDX-License-Identifier: MIT OR GPL-2.0-only
// Copyright (c) 2026 Can Zone Studios
#ifndef ATFS_H
#define ATFS_H

#include <stdint.h>
#include <stddef.h>

#define ATFS_MAGIC        0x53465441u
#define ATFS_VERSION      1u
#define ATFS_VERSION_MIN  1u
#define ATFS_VERSION_MAX  1u
#define ATFS_BLOCK_SIZE   4096u
#define ATFS_MAX_NAME     64
#define ATFS_MAX_FILES    1024
#define ATFS_MAX_PATH     256
#define ATFS_MAX_DEPTH    64

#define ATFS_FLAG_USED    0x1u
#define ATFS_FLAG_DIR     0x2u

typedef uint32_t atfs_id;
#define ATFS_ROOT         0xFFFFFFFFu

enum {
    ATFS_OK        =  0,
    ATFS_E_IO      = -1,
    ATFS_E_NOSPC   = -2,
    ATFS_E_EXIST   = -3,
    ATFS_E_NOENT   = -4,
    ATFS_E_FMT     = -5,
    ATFS_E_INVAL   = -6,
    ATFS_E_FULL    = -7,
    ATFS_E_NOTDIR  = -8,
    ATFS_E_ISDIR   = -9,
    ATFS_E_NOTEMPTY= -10,
    ATFS_E_CRC     = -11,
    ATFS_E_TCRC    = -12
};

typedef struct atfs_dev {
    int      (*read_block)(void *ctx, uint64_t lba, void *buf);
    int      (*write_block)(void *ctx, uint64_t lba, const void *buf);
    uint64_t block_count;
    void    *ctx;
} atfs_dev;

#pragma pack(push, 1)
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t block_size;
    uint32_t reserved;
    uint64_t total_blocks;
    uint64_t free_blocks;
    uint64_t bitmap_start;
    uint64_t bitmap_blocks;
    uint64_t table_start;
    uint64_t table_blocks;
    uint64_t data_start;
    uint32_t table_crc;
    uint32_t sb_crc;
} ATFS_SuperBlock;

typedef struct {
    char     name[ATFS_MAX_NAME];
    uint64_t size;
    uint64_t start_block;
    uint64_t block_count;
    uint32_t flags;
    uint32_t parent;
    uint64_t created_at;
    uint64_t modified_at;
    uint8_t  reserved[16];
} ATFS_FileEntry;
#pragma pack(pop)

_Static_assert(sizeof(ATFS_FileEntry) == 128, "FileEntry 128 bayt olmali");
_Static_assert(sizeof(ATFS_SuperBlock) <= ATFS_BLOCK_SIZE, "SuperBlock bloga sigmali");
_Static_assert((ATFS_MAX_FILES * 128) % ATFS_BLOCK_SIZE == 0,
               "ATFS_MAX_FILES, tablo blogunu tam dolduracak sekilde 32'nin kati olmali");

#define ATFS_TABLE_BLOCKS \
    ((ATFS_MAX_FILES * sizeof(ATFS_FileEntry) + ATFS_BLOCK_SIZE - 1) / ATFS_BLOCK_SIZE)

typedef struct {
    uint32_t files, dirs;
    uint64_t used_blocks;
    uint32_t bad_names;
    uint32_t bad_parents;
    uint32_t bad_sizes;
    uint32_t bad_ranges;
    uint32_t overlaps;
    uint64_t orphan_blocks;
    uint64_t unmarked_blocks;
    uint32_t free_mismatch;
    uint32_t crc_mismatch;
    uint32_t problems;
    uint32_t fixed;
} ATFS_FsckReport;

typedef struct atfs {
    atfs_dev       *dev;
    ATFS_SuperBlock sb;
    ATFS_FileEntry  table[ATFS_MAX_FILES];
    uint8_t         io[ATFS_BLOCK_SIZE];
    uint8_t         bm[ATFS_BLOCK_SIZE];
    uint64_t        bm_idx;
    uint64_t      (*now)(void);
    int             damaged;
    ATFS_FsckReport fsck;
} atfs_t;

typedef void (*atfs_list_cb)(const ATFS_FileEntry *e, void *user);

void atfs_set_clock(atfs_t *fs, uint64_t (*now)(void));

int atfs_format(atfs_t *fs, atfs_dev *dev);
int atfs_mount (atfs_t *fs, atfs_dev *dev);

int atfs_lookup(atfs_t *fs, atfs_id cwd, const char *path, atfs_id *out);
int atfs_create(atfs_t *fs, atfs_id cwd, const char *path, const void *data, uint64_t size);
int atfs_mkdir (atfs_t *fs, atfs_id cwd, const char *path);
int atfs_read  (atfs_t *fs, atfs_id cwd, const char *path, void *buf, uint64_t cap, uint64_t *out_size);
int atfs_delete(atfs_t *fs, atfs_id cwd, const char *path);
int atfs_rmdir (atfs_t *fs, atfs_id cwd, const char *path);
int atfs_rename(atfs_t *fs, atfs_id cwd, const char *from, const char *to);
int atfs_write (atfs_t *fs, atfs_id cwd, const char *path, const void *data, uint64_t size, int append);
int atfs_copy  (atfs_t *fs, atfs_id cwd, const char *src_path, const char *dst_path);
int atfs_fsck  (atfs_t *fs, int fix);

int atfs_list  (atfs_t *fs, atfs_id dir, atfs_list_cb cb, void *user);
int atfs_getpath(atfs_t *fs, atfs_id id, char *buf, size_t cap);
const ATFS_FileEntry *atfs_entry(const atfs_t *fs, atfs_id id);
const char *atfs_strerror(int err);

#endif
