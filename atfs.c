// SPDX-License-Identifier: MIT OR GPL-2.0-only
// Copyright (c) 2026 Can Zone Studios
#include "atfs.h"

static void a_memcpy(void *d, const void *s, size_t n) {
    uint8_t *dd = d; const uint8_t *ss = s;
    while (n--) *dd++ = *ss++;
}
static void a_memset(void *d, int v, size_t n) {
    uint8_t *dd = d;
    while (n--) *dd++ = (uint8_t)v;
}

static int e_used(const ATFS_FileEntry *e) { return (e->flags & ATFS_FLAG_USED) != 0; }
static int e_dir (const ATFS_FileEntry *e) { return (e->flags & ATFS_FLAG_DIR)  != 0; }

static uint64_t blocks_for(uint64_t size) {
    return size / ATFS_BLOCK_SIZE + ((size % ATFS_BLOCK_SIZE) ? 1u : 0u);
}
static size_t name_len(const char *nm) {
    size_t n = 0;
    while (n < ATFS_MAX_NAME && nm[n]) n++;
    return n;
}
static int is_dots(const char *s, size_t len) {
    return (len == 1 && s[0] == '.') || (len == 2 && s[0] == '.' && s[1] == '.');
}
static uint64_t stamp(const atfs_t *fs) { return fs->now ? fs->now() : 0; }

void atfs_set_clock(atfs_t *fs, uint64_t (*now)(void)) { fs->now = now; }

static uint32_t crc32_update(uint32_t crc, const void *data, size_t len) {
    static const uint32_t t[16] = {
        0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu,
        0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
        0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu,
        0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu
    };
    const uint8_t *p = data;
    crc = ~crc;
    while (len--) {
        crc ^= *p++;
        crc = t[crc & 0xF] ^ (crc >> 4);
        crc = t[crc & 0xF] ^ (crc >> 4);
    }
    return ~crc;
}
static uint32_t sb_checksum(const ATFS_SuperBlock *sb) {
    ATFS_SuperBlock tmp;
    a_memcpy(&tmp, sb, sizeof tmp);
    tmp.sb_crc = 0;
    return crc32_update(0, &tmp, sizeof tmp);
}
static uint32_t table_checksum(const atfs_t *fs) {
    return crc32_update(0, fs->table, sizeof fs->table);
}

static int rd(atfs_t *fs, uint64_t lba, void *buf) {
    if (!fs->dev || !fs->dev->read_block || lba >= fs->dev->block_count) return ATFS_E_IO;
    return fs->dev->read_block(fs->dev->ctx, lba, buf) ? ATFS_E_IO : ATFS_OK;
}
static int wr(atfs_t *fs, uint64_t lba, const void *buf) {
    if (!fs->dev || !fs->dev->write_block || lba >= fs->dev->block_count) return ATFS_E_IO;
    return fs->dev->write_block(fs->dev->ctx, lba, buf) ? ATFS_E_IO : ATFS_OK;
}

static int write_sb(atfs_t *fs) {
    fs->sb.sb_crc = sb_checksum(&fs->sb);
    a_memset(fs->io, 0, ATFS_BLOCK_SIZE);
    a_memcpy(fs->io, &fs->sb, sizeof(fs->sb));
    return wr(fs, 0, fs->io);
}
static int write_table(atfs_t *fs) {
    for (uint64_t i = 0; i < fs->sb.table_blocks; i++) {
        int r = wr(fs, fs->sb.table_start + i,
                   (const uint8_t *)fs->table + i * ATFS_BLOCK_SIZE);
        if (r) return r;
    }
    return ATFS_OK;
}
static int write_entry_block(atfs_t *fs, atfs_id id) {
    uint64_t b = id / (ATFS_BLOCK_SIZE / sizeof(ATFS_FileEntry));
    return wr(fs, fs->sb.table_start + b, (const uint8_t *)fs->table + b * ATFS_BLOCK_SIZE);
}
static int commit(atfs_t *fs) {
    fs->sb.table_crc = table_checksum(fs);
    return write_sb(fs);
}
static int writable(const atfs_t *fs) { return fs->damaged ? ATFS_E_TCRC : ATFS_OK; }

#define BITS_PER_BLK ((uint64_t)ATFS_BLOCK_SIZE * 8u)

static int bm_load(atfs_t *fs, uint64_t idx) {
    if (fs->bm_idx == idx) return ATFS_OK;
    int r = rd(fs, fs->sb.bitmap_start + idx, fs->bm);
    fs->bm_idx = r ? UINT64_MAX : idx;
    return r;
}
static int bm_get(atfs_t *fs, uint64_t b, int *out) {
    int r = bm_load(fs, b / BITS_PER_BLK);
    if (r) return r;
    uint64_t o = b % BITS_PER_BLK;
    *out = (fs->bm[o >> 3] >> (o & 7)) & 1;
    return ATFS_OK;
}
static int bm_set_range(atfs_t *fs, uint64_t start, uint64_t n, int val) {
    while (n) {
        uint64_t idx = start / BITS_PER_BLK;
        int r = bm_load(fs, idx);
        if (r) return r;
        uint64_t o = start % BITS_PER_BLK;
        while (n && o < BITS_PER_BLK) {
            if (val) fs->bm[o >> 3] |=  (uint8_t)(1u << (o & 7));
            else     fs->bm[o >> 3] &= (uint8_t)~(1u << (o & 7));
            o++; start++; n--;
        }
        r = wr(fs, fs->sb.bitmap_start + idx, fs->bm);
        if (r) { fs->bm_idx = UINT64_MAX; return r; }
    }
    return ATFS_OK;
}
static int alloc_run(atfs_t *fs, uint64_t n, uint64_t *out) {
    uint64_t run = 0, start = 0;
    for (uint64_t b = fs->sb.data_start; b < fs->sb.total_blocks; b++) {
        int used, r = bm_get(fs, b, &used);
        if (r) return r;
        if (used) { run = 0; continue; }
        if (run == 0) start = b;
        if (++run == n) { *out = start; return ATFS_OK; }
    }
    return ATFS_E_NOSPC;
}
static int range_free(atfs_t *fs, uint64_t start, uint64_t n) {
    if (start < fs->sb.data_start || n > fs->sb.total_blocks ||
        start > fs->sb.total_blocks - n) return 0;
    for (uint64_t b = start; b < start + n; b++) {
        int used;
        if (bm_get(fs, b, &used) || used) return 0;
    }
    return 1;
}
static int write_bytes(atfs_t *fs, uint64_t start, uint64_t off, const uint8_t *data,
                       uint64_t len, uint64_t valid_blocks) {
    while (len) {
        uint64_t blk = off / ATFS_BLOCK_SIZE, o = off % ATFS_BLOCK_SIZE;
        uint64_t chunk = ATFS_BLOCK_SIZE - o;
        if (chunk > len) chunk = len;
        if (chunk < ATFS_BLOCK_SIZE) {
            if (blk < valid_blocks) {
                int r = rd(fs, start + blk, fs->io);
                if (r) return r;
            } else {
                a_memset(fs->io, 0, ATFS_BLOCK_SIZE);
            }
        }
        a_memcpy(fs->io + o, data, (size_t)chunk);
        int r = wr(fs, start + blk, fs->io);
        if (r) return r;
        data += chunk; off += chunk; len -= chunk;
    }
    return ATFS_OK;
}

static int name_eq(const char *ename, const char *s, size_t len) {
    for (size_t i = 0; i < len; i++)
        if (ename[i] != s[i]) return 0;
    return ename[len] == 0;
}

static int find_in(atfs_t *fs, atfs_id dir, const char *name, size_t len) {
    for (int i = 0; i < ATFS_MAX_FILES; i++)
        if (e_used(&fs->table[i]) && fs->table[i].parent == dir &&
            name_eq(fs->table[i].name, name, len))
            return i;
    return -1;
}

static const char *next_comp(const char *p, size_t *len) {
    while (*p == '/') p++;
    if (!*p) return NULL;
    const char *s = p;
    while (*p && *p != '/') p++;
    *len = (size_t)(p - s);
    return s;
}

static int walk(atfs_t *fs, atfs_id cwd, const char *path, int want_parent,
                atfs_id *out, const char **leaf, size_t *leaf_len) {
    atfs_id cur = (path[0] == '/') ? ATFS_ROOT : cwd;
    if (cur != ATFS_ROOT && cur >= ATFS_MAX_FILES) return ATFS_E_INVAL;
    size_t len = 0, nlen = 0;
    const char *c = next_comp(path, &len);

    while (c) {
        const char *nxt = next_comp(c + len, &nlen);
        if (want_parent && !nxt) {
            *leaf = c; *leaf_len = len; *out = cur;
            return ATFS_OK;
        }
        if (len == 1 && c[0] == '.') {
        } else if (len == 2 && c[0] == '.' && c[1] == '.') {
            if (cur != ATFS_ROOT) {
                uint32_t p = fs->table[cur].parent;
                if (p != ATFS_ROOT && p >= ATFS_MAX_FILES) return ATFS_E_FMT;
                cur = p;
            }
        } else {
            if (len >= ATFS_MAX_NAME) return ATFS_E_INVAL;
            int i = find_in(fs, cur, c, len);
            if (i < 0) return ATFS_E_NOENT;
            if (nxt && !e_dir(&fs->table[i])) return ATFS_E_NOTDIR;
            cur = (atfs_id)i;
        }
        c = nxt; len = nlen;
    }
    if (want_parent) return ATFS_E_INVAL;
    *out = cur;
    return ATFS_OK;
}

const ATFS_FileEntry *atfs_entry(const atfs_t *fs, atfs_id id) {
    if (id == ATFS_ROOT || id >= ATFS_MAX_FILES) return NULL;
    return &fs->table[id];
}

int atfs_lookup(atfs_t *fs, atfs_id cwd, const char *path, atfs_id *out) {
    if (!path || !out) return ATFS_E_INVAL;
    return walk(fs, cwd, path, 0, out, NULL, NULL);
}

int atfs_format(atfs_t *fs, atfs_dev *dev) {
    if (!fs || !dev) return ATFS_E_INVAL;
    fs->dev = dev;
    fs->bm_idx = UINT64_MAX;
    fs->damaged = 0;

    uint64_t total     = dev->block_count;
    uint64_t bm_blocks = (total + BITS_PER_BLK - 1) / BITS_PER_BLK;
    uint64_t data_start = 1 + bm_blocks + ATFS_TABLE_BLOCKS;
    if (total < data_start + 1) return ATFS_E_NOSPC;

    a_memset(&fs->sb, 0, sizeof(fs->sb));
    fs->sb.magic         = ATFS_MAGIC;
    fs->sb.version       = ATFS_VERSION;
    fs->sb.block_size    = ATFS_BLOCK_SIZE;
    fs->sb.total_blocks  = total;
    fs->sb.free_blocks   = total - data_start;
    fs->sb.bitmap_start  = 1;
    fs->sb.bitmap_blocks = bm_blocks;
    fs->sb.table_start   = 1 + bm_blocks;
    fs->sb.table_blocks  = ATFS_TABLE_BLOCKS;
    fs->sb.data_start    = data_start;

    for (uint64_t i = 0; i < bm_blocks; i++) {
        a_memset(fs->bm, 0, ATFS_BLOCK_SIZE);
        for (uint64_t bit = 0; bit < BITS_PER_BLK; bit++) {
            uint64_t b = i * BITS_PER_BLK + bit;
            if (b < data_start || b >= total)
                fs->bm[bit >> 3] |= (uint8_t)(1u << (bit & 7));
        }
        int r = wr(fs, fs->sb.bitmap_start + i, fs->bm);
        if (r) return r;
    }

    a_memset(fs->table, 0, sizeof(fs->table));
    int r = write_table(fs);
    if (r) return r;
    return commit(fs);
}

int atfs_mount(atfs_t *fs, atfs_dev *dev) {
    if (!fs || !dev) return ATFS_E_INVAL;
    fs->dev = dev;
    fs->bm_idx = UINT64_MAX;
    fs->damaged = 0;
    int r = rd(fs, 0, fs->io);
    if (r) return r;
    a_memcpy(&fs->sb, fs->io, sizeof(fs->sb));
    if (fs->sb.magic != ATFS_MAGIC ||
        fs->sb.version < ATFS_VERSION_MIN ||
        fs->sb.version > ATFS_VERSION_MAX ||
        fs->sb.block_size != ATFS_BLOCK_SIZE)
        return ATFS_E_FMT;
    if (sb_checksum(&fs->sb) != fs->sb.sb_crc) return ATFS_E_CRC;

    uint64_t bm_blocks = (fs->sb.total_blocks + BITS_PER_BLK - 1) / BITS_PER_BLK;
    if (fs->sb.total_blocks > dev->block_count ||
        fs->sb.table_blocks != ATFS_TABLE_BLOCKS ||
        fs->sb.bitmap_blocks != bm_blocks ||
        fs->sb.bitmap_start != 1 ||
        fs->sb.table_start != 1 + bm_blocks ||
        fs->sb.data_start != fs->sb.table_start + fs->sb.table_blocks ||
        fs->sb.data_start >= fs->sb.total_blocks ||
        fs->sb.free_blocks > fs->sb.total_blocks)
        return ATFS_E_FMT;

    for (uint64_t i = 0; i < fs->sb.table_blocks; i++) {
        r = rd(fs, fs->sb.table_start + i, (uint8_t *)fs->table + i * ATFS_BLOCK_SIZE);
        if (r) return r;
    }
    if (table_checksum(fs) != fs->sb.table_crc) fs->damaged = 1;
    for (int i = 0; i < ATFS_MAX_FILES; i++) {
        if (!e_used(&fs->table[i])) continue;
        uint32_t p = fs->table[i].parent;
        if (p != ATFS_ROOT &&
            (p >= ATFS_MAX_FILES || !e_used(&fs->table[p]) || !e_dir(&fs->table[p])))
            fs->damaged = 1;
    }
    return fs->damaged ? ATFS_E_TCRC : ATFS_OK;
}

static int add_entry(atfs_t *fs, atfs_id parent, const char *name, size_t len,
                     int dir, const void *data, uint64_t size, atfs_id *out_id) {
    int r = writable(fs);
    if (r) return r;
    if (len == 0 || len >= ATFS_MAX_NAME) return ATFS_E_INVAL;
    if (is_dots(name, len)) return ATFS_E_INVAL;
    if (dir) { size = 0; data = NULL; }
    if (size && !data) return ATFS_E_INVAL;
    if (find_in(fs, parent, name, len) >= 0) return ATFS_E_EXIST;

    int slot = -1;
    for (int i = 0; i < ATFS_MAX_FILES; i++)
        if (!e_used(&fs->table[i])) { slot = i; break; }
    if (slot < 0) return ATFS_E_FULL;

    uint64_t n = blocks_for(size);
    if (n > fs->sb.free_blocks) return ATFS_E_NOSPC;
    uint64_t start = 0;

    if (n) {
        r = alloc_run(fs, n, &start);
        if (r) return r;
        r = write_bytes(fs, start, 0, data, size, 0);
        if (r) return r;
        r = bm_set_range(fs, start, n, 1);
        if (r) return r;
    }

    uint64_t ts = stamp(fs);
    ATFS_FileEntry *e = &fs->table[slot];
    a_memset(e, 0, sizeof(*e));
    a_memcpy(e->name, name, len);
    e->size = size;
    e->start_block = start;
    e->block_count = n;
    e->flags = ATFS_FLAG_USED | (dir ? ATFS_FLAG_DIR : 0u);
    e->parent = parent;
    e->created_at = ts;
    e->modified_at = ts;

    r = write_entry_block(fs, (atfs_id)slot);
    if (r) return r;
    fs->sb.free_blocks -= n;
    if (out_id) *out_id = (atfs_id)slot;
    return commit(fs);
}

int atfs_create(atfs_t *fs, atfs_id cwd, const char *path, const void *data, uint64_t size) {
    if (!path) return ATFS_E_INVAL;
    atfs_id parent; const char *leaf; size_t llen;
    int r = walk(fs, cwd, path, 1, &parent, &leaf, &llen);
    if (r) return r;
    return add_entry(fs, parent, leaf, llen, 0, data, size, NULL);
}

int atfs_mkdir(atfs_t *fs, atfs_id cwd, const char *path) {
    if (!path) return ATFS_E_INVAL;
    atfs_id parent; const char *leaf; size_t llen;
    int r = walk(fs, cwd, path, 1, &parent, &leaf, &llen);
    if (r) return r;
    return add_entry(fs, parent, leaf, llen, 1, NULL, 0, NULL);
}

int atfs_read(atfs_t *fs, atfs_id cwd, const char *path, void *buf, uint64_t cap, uint64_t *out_size) {
    if (!path) return ATFS_E_INVAL;
    atfs_id id;
    int r = walk(fs, cwd, path, 0, &id, NULL, NULL);
    if (r) return r;
    if (id == ATFS_ROOT || e_dir(&fs->table[id])) return ATFS_E_ISDIR;
    const ATFS_FileEntry *e = &fs->table[id];

    uint64_t total = e->size < cap ? e->size : cap;
    uint8_t *p = buf;
    uint64_t done = 0;
    for (uint64_t b = 0; done < total; b++) {
        r = rd(fs, e->start_block + b, fs->io);
        if (r) return r;
        uint64_t chunk = total - done;
        if (chunk > ATFS_BLOCK_SIZE) chunk = ATFS_BLOCK_SIZE;
        a_memcpy(p + done, fs->io, (size_t)chunk);
        done += chunk;
    }
    if (out_size) *out_size = done;
    return ATFS_OK;
}

static int swap_data(atfs_t *fs, atfs_id id, uint64_t ns, uint64_t n, uint64_t size) {
    ATFS_FileEntry *e = &fs->table[id];
    uint64_t old_start = e->start_block, old_n = e->block_count;

    e->start_block = n ? ns : 0;
    e->block_count = n;
    e->size = size;
    e->modified_at = stamp(fs);
    int r = write_entry_block(fs, id);
    if (r) return r;
    if (old_n) {
        r = bm_set_range(fs, old_start, old_n, 0);
        if (r) return r;
    }
    fs->sb.free_blocks = fs->sb.free_blocks + old_n - n;
    return commit(fs);
}

static int rewrite_file(atfs_t *fs, atfs_id id, const uint8_t *data, uint64_t size, int append) {
    ATFS_FileEntry *e = &fs->table[id];
    uint64_t old_size = append ? e->size : 0;
    if (size > UINT64_MAX - old_size) return ATFS_E_INVAL;
    uint64_t new_size = old_size + size;
    uint64_t old_start = e->start_block, old_n = e->block_count;
    uint64_t new_n = blocks_for(new_size);
    uint64_t keep = blocks_for(old_size);
    int r;

    if (append && size == 0) return ATFS_OK;
    if (new_n <= old_n) {
        if (size) {
            r = write_bytes(fs, old_start, old_size, data, size, keep);
            if (r) return r;
        }
        uint64_t freed = old_n - new_n;
        e->size = new_size;
        e->block_count = new_n;
        if (!new_n) e->start_block = 0;
        e->modified_at = stamp(fs);
        r = write_entry_block(fs, id);
        if (r) return r;
        if (freed) {
            r = bm_set_range(fs, old_start + new_n, freed, 0);
            if (r) return r;
            fs->sb.free_blocks += freed;
        }
        return commit(fs);
    }

    uint64_t extra = new_n - old_n;

    if (append && old_n && extra <= fs->sb.free_blocks &&
        range_free(fs, old_start + old_n, extra)) {
        r = bm_set_range(fs, old_start + old_n, extra, 1);
        if (r) return r;
        r = write_bytes(fs, old_start, old_size, data, size, keep);
        if (r) { bm_set_range(fs, old_start + old_n, extra, 0); return r; }
        e->size = new_size;
        e->block_count = new_n;
        e->modified_at = stamp(fs);
        r = write_entry_block(fs, id);
        if (r) return r;
        fs->sb.free_blocks -= extra;
        return commit(fs);
    }
    uint64_t ns = 0;
    if (new_n > fs->sb.free_blocks) return ATFS_E_NOSPC;
    r = alloc_run(fs, new_n, &ns);
    if (r) return r;
    r = bm_set_range(fs, ns, new_n, 1);
    if (r) return r;
    for (uint64_t b = 0; b < keep && !r; b++) {
        r = rd(fs, old_start + b, fs->io);
        if (!r) r = wr(fs, ns + b, fs->io);
    }
    if (!r && size) r = write_bytes(fs, ns, old_size, data, size, keep);
    if (r) { bm_set_range(fs, ns, new_n, 0); return r; }
    return swap_data(fs, id, ns, new_n, new_size);
}

int atfs_write(atfs_t *fs, atfs_id cwd, const char *path, const void *data, uint64_t size, int append) {
    if (!path || (size && !data)) return ATFS_E_INVAL;
    int r = writable(fs);
    if (r) return r;
    atfs_id parent; const char *leaf; size_t llen;
    r = walk(fs, cwd, path, 1, &parent, &leaf, &llen);
    if (r) return r;
    if (llen >= ATFS_MAX_NAME) return ATFS_E_INVAL;
    if (is_dots(leaf, llen)) return ATFS_E_ISDIR;

    int i = find_in(fs, parent, leaf, llen);
    if (i < 0) return add_entry(fs, parent, leaf, llen, 0, data, size, NULL);
    if (e_dir(&fs->table[i])) return ATFS_E_ISDIR;
    return rewrite_file(fs, (atfs_id)i, data, size, append);
}

int atfs_delete(atfs_t *fs, atfs_id cwd, const char *path) {
    if (!path) return ATFS_E_INVAL;
    int r = writable(fs);
    if (r) return r;
    atfs_id id;
    r = walk(fs, cwd, path, 0, &id, NULL, NULL);
    if (r) return r;
    if (id == ATFS_ROOT || e_dir(&fs->table[id])) return ATFS_E_ISDIR;
    uint64_t start = fs->table[id].start_block, n = fs->table[id].block_count;

    a_memset(&fs->table[id], 0, sizeof(ATFS_FileEntry));
    r = write_entry_block(fs, id);
    if (r) return r;
    if (n) {
        r = bm_set_range(fs, start, n, 0);
        if (r) return r;
        fs->sb.free_blocks += n;
    }
    return commit(fs);
}

int atfs_rmdir(atfs_t *fs, atfs_id cwd, const char *path) {
    if (!path) return ATFS_E_INVAL;
    int r = writable(fs);
    if (r) return r;
    atfs_id id;
    r = walk(fs, cwd, path, 0, &id, NULL, NULL);
    if (r) return r;
    if (id == ATFS_ROOT) return ATFS_E_INVAL;
    if (!e_dir(&fs->table[id])) return ATFS_E_NOTDIR;
    if (id == cwd) return ATFS_E_INVAL;
    for (int i = 0; i < ATFS_MAX_FILES; i++)
        if (e_used(&fs->table[i]) && fs->table[i].parent == id)
            return ATFS_E_NOTEMPTY;
    a_memset(&fs->table[id], 0, sizeof(ATFS_FileEntry));
    r = write_entry_block(fs, id);
    if (r) return r;
    return commit(fs);
}

int atfs_rename(atfs_t *fs, atfs_id cwd, const char *from, const char *to) {
    if (!from || !to) return ATFS_E_INVAL;
    int r = writable(fs);
    if (r) return r;
    atfs_id id;
    r = walk(fs, cwd, from, 0, &id, NULL, NULL);
    if (r) return r;
    if (id == ATFS_ROOT) return ATFS_E_INVAL;

    atfs_id new_parent;
    char newname[ATFS_MAX_NAME];
    size_t nlen;

    atfs_id dst;
    r = walk(fs, cwd, to, 0, &dst, NULL, NULL);
    if (r == ATFS_OK) {
        if (dst != ATFS_ROOT && !e_dir(&fs->table[dst])) return ATFS_E_EXIST;
        new_parent = dst;
        nlen = name_len(fs->table[id].name);
        a_memcpy(newname, fs->table[id].name, nlen);
    } else if (r == ATFS_E_NOENT) {
        const char *leaf; size_t llen;
        r = walk(fs, cwd, to, 1, &new_parent, &leaf, &llen);
        if (r) return r;
        if (llen == 0 || llen >= ATFS_MAX_NAME) return ATFS_E_INVAL;
        if (is_dots(leaf, llen)) return ATFS_E_INVAL;
        a_memcpy(newname, leaf, llen);
        nlen = llen;
    } else {
        return r;
    }
    if (e_dir(&fs->table[id])) {
        atfs_id p = new_parent;
        for (int depth = 0; p != ATFS_ROOT && depth <= ATFS_MAX_FILES; depth++) {
            if (p == id) return ATFS_E_INVAL;
            p = fs->table[p].parent;
        }
    }
    int ex = find_in(fs, new_parent, newname, nlen);
    if (ex >= 0 && (atfs_id)ex != id) return ATFS_E_EXIST;

    a_memset(fs->table[id].name, 0, ATFS_MAX_NAME);
    a_memcpy(fs->table[id].name, newname, nlen);
    fs->table[id].parent = new_parent;
    r = write_entry_block(fs, id);
    if (r) return r;
    return commit(fs);
}

static int count_tree(atfs_t *fs, atfs_id id, uint32_t *entries, uint64_t *blocks, int depth) {
    if (depth > ATFS_MAX_DEPTH) return ATFS_E_INVAL;
    (*entries)++;
    *blocks += fs->table[id].block_count;
    if (e_dir(&fs->table[id])) {
        for (int i = 0; i < ATFS_MAX_FILES; i++)
            if (e_used(&fs->table[i]) && fs->table[i].parent == id) {
                int r = count_tree(fs, (atfs_id)i, entries, blocks, depth + 1);
                if (r) return r;
            }
    }
    return ATFS_OK;
}

static int clone_blocks(atfs_t *fs, atfs_id dst, atfs_id src) {
    uint64_t n = fs->table[src].block_count, size = fs->table[src].size;
    uint64_t sstart = fs->table[src].start_block, ns = 0;
    int r;
    if (n) {
        if (n > fs->sb.free_blocks) return ATFS_E_NOSPC;
        r = alloc_run(fs, n, &ns);
        if (r) return r;
        r = bm_set_range(fs, ns, n, 1);
        if (r) return r;
        for (uint64_t b = 0; b < n; b++) {
            r = rd(fs, sstart + b, fs->io);
            if (!r) r = wr(fs, ns + b, fs->io);
            if (r) { bm_set_range(fs, ns, n, 0); return r; }
        }
    }
    return swap_data(fs, dst, ns, n, size);
}

static int copy_tree(atfs_t *fs, atfs_id src, atfs_id dst_parent, const char *name, size_t nlen,
                     int depth, atfs_id *out) {
    if (depth > ATFS_MAX_DEPTH) return ATFS_E_INVAL;
    atfs_id nid = ATFS_ROOT;
    int r = add_entry(fs, dst_parent, name, nlen, e_dir(&fs->table[src]), NULL, 0, &nid);
    if (r) return r;
    if (out) *out = nid;

    if (!e_dir(&fs->table[src])) return clone_blocks(fs, nid, src);

    for (int i = 0; i < ATFS_MAX_FILES; i++) {
        if (!e_used(&fs->table[i]) || fs->table[i].parent != src) continue;
        char cn[ATFS_MAX_NAME];
        size_t cl = name_len(fs->table[i].name);
        a_memcpy(cn, fs->table[i].name, cl);
        r = copy_tree(fs, (atfs_id)i, nid, cn, cl, depth + 1, NULL);
        if (r) return r;
    }
    return ATFS_OK;
}

static void remove_tree(atfs_t *fs, atfs_id id) {
    for (int i = 0; i < ATFS_MAX_FILES; i++)
        if (e_used(&fs->table[i]) && fs->table[i].parent == id)
            remove_tree(fs, (atfs_id)i);
    uint64_t start = fs->table[id].start_block, n = fs->table[id].block_count;
    a_memset(&fs->table[id], 0, sizeof(ATFS_FileEntry));
    if (write_entry_block(fs, id)) return;
    if (n) {
        if (bm_set_range(fs, start, n, 0)) return;
        fs->sb.free_blocks += n;
    }
    commit(fs);
}

int atfs_copy(atfs_t *fs, atfs_id cwd, const char *src_path, const char *dst_path) {
    if (!src_path || !dst_path) return ATFS_E_INVAL;
    int r = writable(fs);
    if (r) return r;

    atfs_id src;
    r = walk(fs, cwd, src_path, 0, &src, NULL, NULL);
    if (r) return r;
    if (src == ATFS_ROOT) return ATFS_E_INVAL;
    int src_is_dir = e_dir(&fs->table[src]);

    atfs_id dparent;
    char name[ATFS_MAX_NAME];
    size_t nlen;

    atfs_id dst;
    r = walk(fs, cwd, dst_path, 0, &dst, NULL, NULL);
    if (r == ATFS_OK) {
        if (dst == ATFS_ROOT || e_dir(&fs->table[dst])) {
            dparent = dst;
            nlen = name_len(fs->table[src].name);
            a_memcpy(name, fs->table[src].name, nlen);
        } else {
            if (src_is_dir) return ATFS_E_NOTDIR;
            if (dst == src) return ATFS_E_INVAL;
            dparent = fs->table[dst].parent;
            nlen = name_len(fs->table[dst].name);
            a_memcpy(name, fs->table[dst].name, nlen);
        }
    } else if (r == ATFS_E_NOENT) {
        const char *leaf; size_t llen;
        r = walk(fs, cwd, dst_path, 1, &dparent, &leaf, &llen);
        if (r) return r;
        if (llen == 0 || llen >= ATFS_MAX_NAME || is_dots(leaf, llen)) return ATFS_E_INVAL;
        a_memcpy(name, leaf, llen);
        nlen = llen;
    } else {
        return r;
    }
    if (src_is_dir) {
        atfs_id p = dparent;
        for (int depth = 0; p != ATFS_ROOT && depth <= ATFS_MAX_FILES; depth++) {
            if (p == src) return ATFS_E_INVAL;
            p = fs->table[p].parent;
        }
    }

    int ex = find_in(fs, dparent, name, nlen);
    if (ex >= 0) {
        if ((atfs_id)ex == src) return ATFS_E_INVAL;
        if (src_is_dir || e_dir(&fs->table[ex])) return ATFS_E_EXIST;
        return clone_blocks(fs, (atfs_id)ex, src);
    }
    uint32_t need_entries = 0; uint64_t need_blocks = 0;
    r = count_tree(fs, src, &need_entries, &need_blocks, 0);
    if (r) return r;
    uint32_t free_slots = 0;
    for (int i = 0; i < ATFS_MAX_FILES; i++) if (!e_used(&fs->table[i])) free_slots++;
    if (need_entries > free_slots) return ATFS_E_FULL;
    if (need_blocks > fs->sb.free_blocks) return ATFS_E_NOSPC;

    atfs_id newroot = ATFS_ROOT;
    r = copy_tree(fs, src, dparent, name, nlen, 0, &newroot);
    if (r && newroot != ATFS_ROOT) remove_tree(fs, newroot);
    return r;
}

int atfs_list(atfs_t *fs, atfs_id dir, atfs_list_cb cb, void *user) {
    if (!fs || !cb) return 0;
    int count = 0;
    for (int i = 0; i < ATFS_MAX_FILES; i++)
        if (e_used(&fs->table[i]) && fs->table[i].parent == dir) {
            cb(&fs->table[i], user);
            count++;
        }
    return count;
}

int atfs_getpath(atfs_t *fs, atfs_id id, char *buf, size_t cap) {
    if (!buf || cap < 2) return ATFS_E_INVAL;
    if (id == ATFS_ROOT) { buf[0] = '/'; buf[1] = 0; return ATFS_OK; }

    size_t pos = cap - 1;
    buf[pos] = 0;
    atfs_id cur = id;
    for (int depth = 0; cur != ATFS_ROOT; depth++) {
        if (depth > ATFS_MAX_FILES || cur >= ATFS_MAX_FILES) return ATFS_E_FMT;
        const char *nm = fs->table[cur].name;
        size_t len = name_len(nm);
        if (pos < len + 1) return ATFS_E_INVAL;
        pos -= len;
        a_memcpy(buf + pos, nm, len);
        buf[--pos] = '/';
        cur = fs->table[cur].parent;
    }
    size_t n = cap - pos;
    for (size_t i = 0; i < n; i++) buf[i] = buf[pos + i];
    return ATFS_OK;
}

static size_t u2s(uint32_t v, char *out) {
    char t[11]; size_t n = 0, k = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n) out[k++] = t[--n];
    return k;
}

static void ensure_unique(atfs_t *fs, atfs_id id) {
    ATFS_FileEntry *e = &fs->table[id];
    size_t len = name_len(e->name);
    int clash = 0;
    for (int j = 0; j < ATFS_MAX_FILES; j++)
        if ((atfs_id)j != id && e_used(&fs->table[j]) && fs->table[j].parent == e->parent &&
            name_eq(fs->table[j].name, e->name, len)) { clash = 1; break; }
    if (!clash) return;

    char base[ATFS_MAX_NAME];
    a_memcpy(base, e->name, len);
    for (uint32_t k = 1; k < 100000; k++) {
        char suf[12]; size_t sl = 0;
        suf[sl++] = '~';
        sl += u2s(k, suf + sl);
        size_t keep = len;
        if (keep + sl > ATFS_MAX_NAME - 1) keep = ATFS_MAX_NAME - 1 - sl;
        char cand[ATFS_MAX_NAME];
        a_memset(cand, 0, sizeof cand);
        a_memcpy(cand, base, keep);
        a_memcpy(cand + keep, suf, sl);
        size_t cl = keep + sl;
        int used = 0;
        for (int j = 0; j < ATFS_MAX_FILES; j++)
            if ((atfs_id)j != id && e_used(&fs->table[j]) && fs->table[j].parent == e->parent &&
                name_eq(fs->table[j].name, cand, cl)) { used = 1; break; }
        if (!used) { a_memset(e->name, 0, ATFS_MAX_NAME); a_memcpy(e->name, cand, cl); return; }
    }
}

static int entry_range_ok(const atfs_t *fs, const ATFS_FileEntry *e) {
    if (e_dir(e) || e->block_count == 0) return 1;
    return e->start_block >= fs->sb.data_start &&
           e->start_block <  fs->sb.total_blocks &&
           e->block_count <= fs->sb.total_blocks - e->start_block;
}

static void bits_set(uint8_t *bm, uint64_t from, uint64_t to) {
    for (uint64_t o = from; o < to; o++) bm[o >> 3] |= (uint8_t)(1u << (o & 7));
}

int atfs_fsck(atfs_t *fs, int fix) {
    ATFS_FsckReport *R = &fs->fsck;
    a_memset(R, 0, sizeof *R);
    int dirty = 0;
    uint64_t total = fs->sb.total_blocks, ds = fs->sb.data_start;
    if (table_checksum(fs) != fs->sb.table_crc) {
        R->crc_mismatch = 1; R->problems++;
        if (fix) R->fixed++;
    }
    for (int i = 0; i < ATFS_MAX_FILES; i++) {
        ATFS_FileEntry *e = &fs->table[i];
        if (!e_used(e)) continue;
        if (e_dir(e)) R->dirs++; else R->files++;
        if (e->name[0] == 0 || e->name[ATFS_MAX_NAME - 1] != 0) {
            R->bad_names++; R->problems++;
            if (fix) {
                e->name[ATFS_MAX_NAME - 1] = 0;
                if (!e->name[0]) {
                    const char *pre = "kayip_"; size_t k = 0;
                    while (pre[k]) { e->name[k] = pre[k]; k++; }
                    u2s((uint32_t)i, e->name + k);
                }
                dirty = 1; R->fixed++;
            }
        }
        uint32_t p = e->parent;
        if (p != ATFS_ROOT &&
            (p >= ATFS_MAX_FILES || p == (uint32_t)i ||
             !e_used(&fs->table[p]) || !e_dir(&fs->table[p]))) {
            R->bad_parents++; R->problems++;
            if (fix) { e->parent = ATFS_ROOT; dirty = 1; R->fixed++; }
        }
        if (e_dir(e)) {
            if (e->size || e->block_count || e->start_block) {
                R->bad_sizes++; R->problems++;
                if (fix) { e->size = 0; e->block_count = 0; e->start_block = 0; dirty = 1; R->fixed++; }
            }
        } else if (!entry_range_ok(fs, e)) {
            R->bad_ranges++; R->problems++;
            if (fix) { e->size = 0; e->block_count = 0; e->start_block = 0; dirty = 1; R->fixed++; }
        } else {
            uint64_t need = blocks_for(e->size);
            if (need != e->block_count) {
                R->bad_sizes++; R->problems++;
                if (fix) {
                    if (need > e->block_count) e->size = e->block_count * ATFS_BLOCK_SIZE;
                    else                       e->block_count = need;
                    if (!e->block_count) e->start_block = 0;
                    dirty = 1; R->fixed++;
                }
            }
        }
    }
    for (int i = 0; i < ATFS_MAX_FILES; i++) {
        ATFS_FileEntry *e = &fs->table[i];
        if (!e_used(e)) continue;
        atfs_id c = (atfs_id)i; int steps = 0, loop = 0;
        while (c != ATFS_ROOT) {
            if (c >= ATFS_MAX_FILES || !e_used(&fs->table[c])) break;
            if (++steps > ATFS_MAX_FILES) { loop = 1; break; }
            c = fs->table[c].parent;
        }
        if (loop) {
            R->bad_parents++; R->problems++;
            if (fix) { e->parent = ATFS_ROOT; dirty = 1; R->fixed++; }
        }
    }
    if (fix && dirty)
        for (int i = 0; i < ATFS_MAX_FILES; i++)
            if (e_used(&fs->table[i])) ensure_unique(fs, (atfs_id)i);
    for (int i = 0; i < ATFS_MAX_FILES; i++) {
        const ATFS_FileEntry *a = &fs->table[i];
        if (!e_used(a) || e_dir(a) || !a->block_count || !entry_range_ok(fs, a)) continue;
        for (int j = i + 1; j < ATFS_MAX_FILES; j++) {
            const ATFS_FileEntry *b = &fs->table[j];
            if (!e_used(b) || e_dir(b) || !b->block_count || !entry_range_ok(fs, b)) continue;
            if (a->start_block < b->start_block + b->block_count &&
                b->start_block < a->start_block + a->block_count) {
                R->overlaps++; R->problems++;
            }
        }
        R->used_blocks += a->block_count;
    }
    uint64_t free_calc = 0;
    int bm_err = 0;
    fs->bm_idx = UINT64_MAX;
    for (uint64_t bi = 0; bi < fs->sb.bitmap_blocks; bi++) {
        uint64_t lo = bi * BITS_PER_BLK, hi = lo + BITS_PER_BLK;
        a_memset(fs->io, 0, ATFS_BLOCK_SIZE);
        if (lo < ds)    bits_set(fs->io, 0, (ds < hi ? ds : hi) - lo);
        if (hi > total) bits_set(fs->io, (total > lo ? total : lo) - lo, BITS_PER_BLK);
        for (int i = 0; i < ATFS_MAX_FILES; i++) {
            const ATFS_FileEntry *e = &fs->table[i];
            if (!e_used(e) || e_dir(e) || !e->block_count || !entry_range_ok(fs, e)) continue;
            uint64_t s = e->start_block, t = s + e->block_count;
            if (t <= lo || s >= hi) continue;
            bits_set(fs->io, (s > lo ? s : lo) - lo, (t < hi ? t : hi) - lo);
        }
        int r = rd(fs, fs->sb.bitmap_start + bi, fs->bm);
        if (r) { fs->bm_idx = UINT64_MAX; return r; }

        int differ = 0;
        for (size_t k = 0; k < ATFS_BLOCK_SIZE; k++) {
            uint8_t x = (uint8_t)(fs->bm[k] ^ fs->io[k]);
            if (x) {
                differ = 1;
                for (int j = 0; j < 8; j++) if ((x >> j) & 1) {
                    if ((fs->bm[k] >> j) & 1) R->orphan_blocks++;
                    else                       R->unmarked_blocks++;
                }
            }
            for (int j = 0; j < 8; j++) if (!((fs->io[k] >> j) & 1)) free_calc++;
        }
        if (differ && fix) {
            r = wr(fs, fs->sb.bitmap_start + bi, fs->io);
            if (r) bm_err = r;
        }
    }
    fs->bm_idx = UINT64_MAX;
    if (R->orphan_blocks)   { R->problems++; if (fix && !bm_err) R->fixed++; }
    if (R->unmarked_blocks) { R->problems++; if (fix && !bm_err) R->fixed++; }
    if (bm_err) return bm_err;

    if (free_calc != fs->sb.free_blocks) {
        R->free_mismatch = 1; R->problems++;
        if (fix) { fs->sb.free_blocks = free_calc; R->fixed++; }
    }
    if (fix && R->problems) {
        int r = dirty ? write_table(fs) : ATFS_OK;
        if (r) return r;
        r = commit(fs);
        if (r) return r;
        fs->damaged = 0;
    }
    return (int)R->problems;
}

const char *atfs_strerror(int err) {
    switch (err) {
    case ATFS_OK:         return "Basarili";
    case ATFS_E_IO:       return "Aygit G/C hatasi";
    case ATFS_E_NOSPC:    return "Diskte yeterli ardisik bos yer yok";
    case ATFS_E_EXIST:    return "Bu isimde bir kayit zaten var";
    case ATFS_E_NOENT:    return "Dosya veya dizin bulunamadi";
    case ATFS_E_FMT:      return "Gecerli bir ATFS diski degil";
    case ATFS_E_INVAL:    return "Gecersiz yol veya arguman";
    case ATFS_E_FULL:     return "Kayit tablosu dolu";
    case ATFS_E_NOTDIR:   return "Bu bir dizin degil";
    case ATFS_E_ISDIR:    return "Bu bir dizin (dosya bekleniyordu)";
    case ATFS_E_NOTEMPTY: return "Dizin bos degil";
    case ATFS_E_CRC:      return "Superblok CRC hatasi (disk bozuk)";
    case ATFS_E_TCRC:     return "Kayit tablosu bozuk, disk salt-okunur: once 'fsck /f' calistir";
    default:              return "Bilinmeyen hata";
    }
}
