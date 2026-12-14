// SPDX-License-Identifier: MIT OR GPL-2.0-only
// Copyright (c) 2026 Can Zone Studios
#include "atfs_disk.h"

static int atfs_disk_read_cb(void *ctx, uint64_t atfs_lba, void *buf) {
    atfs_disk_t *d = (atfs_disk_t *)ctx;
    if (!d || !d->hw_read || !buf || d->hw_block_size == 0) return -1;

    if (ATFS_BLOCK_SIZE >= d->hw_block_size && (ATFS_BLOCK_SIZE % d->hw_block_size) == 0) {
        uint64_t scale = ATFS_BLOCK_SIZE / d->hw_block_size;
        if (atfs_lba > UINT64_MAX / scale) return -1;
        uint64_t rel_lba = atfs_lba * scale;
        if (rel_lba > d->part_lba_count || scale > d->part_lba_count - rel_lba) return -1;

        uint64_t abs_lba = d->part_start_lba + rel_lba;
        if (abs_lba < d->part_start_lba) return -1;

        return d->hw_read(d->hw_ctx, abs_lba, (uint32_t)scale, buf);
    }

    if (d->hw_block_size > ATFS_BLOCK_SIZE && (d->hw_block_size % ATFS_BLOCK_SIZE) == 0) {
        uint64_t ratio = d->hw_block_size / ATFS_BLOCK_SIZE;
        uint64_t rel_hw = atfs_lba / ratio;
        uint64_t sub_idx = atfs_lba % ratio;
        if (rel_hw >= d->part_lba_count) return -1;

        uint64_t abs_hw = d->part_start_lba + rel_hw;
        if (abs_hw < d->part_start_lba) return -1;

        uint8_t tmp[4096];
        if (d->hw_block_size > sizeof(tmp)) return -1;

        if (d->hw_read(d->hw_ctx, abs_hw, 1, tmp) != 0) return -1;

        const uint8_t *src = tmp + (sub_idx * ATFS_BLOCK_SIZE);
        uint8_t *dst = (uint8_t *)buf;
        for (size_t i = 0; i < ATFS_BLOCK_SIZE; i++) dst[i] = src[i];
        return 0;
    }

    return -1;
}

static int atfs_disk_write_cb(void *ctx, uint64_t atfs_lba, const void *buf) {
    atfs_disk_t *d = (atfs_disk_t *)ctx;
    if (!d || !d->hw_write || !buf || d->hw_block_size == 0) return -1;

    if (ATFS_BLOCK_SIZE >= d->hw_block_size && (ATFS_BLOCK_SIZE % d->hw_block_size) == 0) {
        uint64_t scale = ATFS_BLOCK_SIZE / d->hw_block_size;
        if (atfs_lba > UINT64_MAX / scale) return -1;
        uint64_t rel_lba = atfs_lba * scale;
        if (rel_lba > d->part_lba_count || scale > d->part_lba_count - rel_lba) return -1;

        uint64_t abs_lba = d->part_start_lba + rel_lba;
        if (abs_lba < d->part_start_lba) return -1;

        int rc = d->hw_write(d->hw_ctx, abs_lba, (uint32_t)scale, buf);
        if (rc != 0) return rc;
        if (d->hw_flush) return d->hw_flush(d->hw_ctx);
        return 0;
    }

    if (d->hw_block_size > ATFS_BLOCK_SIZE && (d->hw_block_size % ATFS_BLOCK_SIZE) == 0) {
        uint64_t ratio = d->hw_block_size / ATFS_BLOCK_SIZE;
        uint64_t rel_hw = atfs_lba / ratio;
        uint64_t sub_idx = atfs_lba % ratio;
        if (rel_hw >= d->part_lba_count) return -1;

        uint64_t abs_hw = d->part_start_lba + rel_hw;
        if (abs_hw < d->part_start_lba) return -1;

        uint8_t tmp[4096];
        if (d->hw_block_size > sizeof(tmp)) return -1;

        if (d->hw_read) {
            if (d->hw_read(d->hw_ctx, abs_hw, 1, tmp) != 0) return -1;
        } else {
            for (size_t i = 0; i < d->hw_block_size; i++) tmp[i] = 0;
        }

        const uint8_t *src = (const uint8_t *)buf;
        uint8_t *dst = tmp + (sub_idx * ATFS_BLOCK_SIZE);
        for (size_t i = 0; i < ATFS_BLOCK_SIZE; i++) dst[i] = src[i];

        int rc = d->hw_write(d->hw_ctx, abs_hw, 1, tmp);
        if (rc != 0) return rc;
        if (d->hw_flush) return d->hw_flush(d->hw_ctx);
        return 0;
    }

    return -1;
}

int atfs_disk_init(atfs_disk_t *d) {
    if (!d || !d->hw_read || !d->hw_write || d->hw_block_size == 0) return -1;
    if (d->part_start_lba > d->hw_total_lba) return -1;
    if (d->part_lba_count == 0 || d->part_lba_count > d->hw_total_lba - d->part_start_lba) return -1;

    uint64_t atfs_blocks = 0;
    if (ATFS_BLOCK_SIZE >= d->hw_block_size && (ATFS_BLOCK_SIZE % d->hw_block_size) == 0) {
        uint64_t scale = ATFS_BLOCK_SIZE / d->hw_block_size;
        atfs_blocks = d->part_lba_count / scale;
    } else if (d->hw_block_size > ATFS_BLOCK_SIZE && (d->hw_block_size % ATFS_BLOCK_SIZE) == 0) {
        uint64_t ratio = d->hw_block_size / ATFS_BLOCK_SIZE;
        if (d->part_lba_count > UINT64_MAX / ratio) return -1;
        atfs_blocks = d->part_lba_count * ratio;
    } else {
        return -1;
    }

    if (atfs_blocks == 0) return -1;

    d->dev.read_block  = atfs_disk_read_cb;
    d->dev.write_block = atfs_disk_write_cb;
    d->dev.block_count = atfs_blocks;
    d->dev.ctx         = d;
    return 0;
}

int atfs_disk_flush(atfs_disk_t *d) {
    if (!d) return -1;
    if (d->hw_flush) return d->hw_flush(d->hw_ctx);
    return 0;
}