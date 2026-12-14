// SPDX-License-Identifier: MIT OR GPL-2.0-only
// Copyright (c) 2026 Can Zone Studios
#ifndef ATFS_DISK_H
#define ATFS_DISK_H

#include <stdint.h>
#include <stddef.h>
#include "atfs.h"

typedef int (*atfs_hw_read_fn)(void *hw_ctx, uint64_t lba, uint32_t count, void *buf);
typedef int (*atfs_hw_write_fn)(void *hw_ctx, uint64_t lba, uint32_t count, const void *buf);
typedef int (*atfs_hw_flush_fn)(void *hw_ctx);

typedef struct {
    void             *hw_ctx;
    uint64_t          hw_total_lba;
    uint32_t          hw_block_size;
    uint64_t          part_start_lba;
    uint64_t          part_lba_count;
    atfs_hw_read_fn   hw_read;
    atfs_hw_write_fn  hw_write;
    atfs_hw_flush_fn  hw_flush;
    atfs_dev          dev;
} atfs_disk_t;

int atfs_disk_init(atfs_disk_t *d);
int atfs_disk_flush(atfs_disk_t *d);

#endif