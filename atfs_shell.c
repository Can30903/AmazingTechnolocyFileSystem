// SPDX-License-Identifier: MIT OR GPL-2.0-only
// Copyright (c) 2026 Can Zone Studios
#include "atfs_shell.h"

static size_t sl(const char *s) { size_t n = 0; while (s[n]) n++; return n; }

static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static int ieq(const char *a, const char *b) {
    while (*a && lower(*a) == lower(*b)) { a++; b++; }
    return lower(*a) == lower(*b);
}

static char *skip_sp(char *s) { while (*s == ' ' || *s == '\t') s++; return s; }
static void trim_end(char *s) {
    size_t n = sl(s);
    while (n && (s[n-1] == ' ' || s[n-1] == '\t' || s[n-1] == '\r' || s[n-1] == '\n'))
        s[--n] = 0;
}
static char *next_tok(char **p) {
    char *s = skip_sp(*p);
    if (!*s) { *p = s; return NULL; }
    char *t = s;
    while (*s && *s != ' ' && *s != '\t') s++;
    if (*s) *s++ = 0;
    *p = s;
    return t;
}
static void fixslash(char *s) { for (; *s; s++) if (*s == '\\') *s = '/'; }

static void w(atfs_shell *sh, const char *s) { sh->write(s); }

static void put_u64(atfs_shell *sh, uint64_t v) {
    char b[21]; int i = 20; b[i] = 0;
    if (!v) b[--i] = '0';
    while (v) { b[--i] = (char)('0' + v % 10); v /= 10; }
    w(sh, b + i);
}
static void put_u64_pad(atfs_shell *sh, uint64_t v, int width) {
    int digits = 1;
    for (uint64_t t = v; t >= 10; t /= 10) digits++;
    for (int i = digits; i < width; i++) w(sh, " ");
    put_u64(sh, v);
}
static void put_err(atfs_shell *sh, int rc) {
    w(sh, "Hata: "); w(sh, atfs_strerror(rc)); w(sh, "\n");
}
static void put_n2(atfs_shell *sh, uint32_t v) {
    char b[3] = { (char)('0' + (v / 10) % 10), (char)('0' + v % 10), 0 };
    w(sh, b);
}
static void put_time(atfs_shell *sh, uint64_t t, int with_sec) {
    if (!t) { w(sh, with_sec ? "-" : "                "); return; }
    uint64_t days = t / 86400, rem = t % 86400;
    int64_t z = (int64_t)days + 719468;
    int64_t era = z / 146097;
    uint32_t doe = (uint32_t)(z - era * 146097);
    uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = (int64_t)yoe + era * 400;
    uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    uint32_t mp = (5 * doy + 2) / 153;
    uint32_t d = doy - (153 * mp + 2) / 5 + 1;
    uint32_t m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) y++;
    put_u64(sh, (uint64_t)y); w(sh, "-"); put_n2(sh, m); w(sh, "-"); put_n2(sh, d);
    w(sh, " "); put_n2(sh, (uint32_t)(rem / 3600)); w(sh, ":"); put_n2(sh, (uint32_t)(rem % 3600 / 60));
    if (with_sec) { w(sh, ":"); put_n2(sh, (uint32_t)(rem % 60)); }
    if (with_sec) w(sh, " UTC");
}
typedef struct { atfs_shell *sh; int files, dirs; uint64_t bytes; } dir_ctx;

static void dir_cb(const ATFS_FileEntry *e, void *u) {
    dir_ctx *c = u;
    w(c->sh, " "); put_time(c->sh, e->modified_at, 0); w(c->sh, "  ");
    if (e->flags & ATFS_FLAG_DIR) {
        w(c->sh, "  <DIR>         "); c->dirs++;
    } else {
        put_u64_pad(c->sh, e->size, 14); w(c->sh, "  ");
        c->files++; c->bytes += e->size;
    }
    w(c->sh, e->name); w(c->sh, "\n");
}

static void cmd_dir(atfs_shell *sh, const char *arg) {
    atfs_id id;
    int rc = atfs_lookup(sh->fs, sh->cwd, arg ? arg : ".", &id);
    if (rc) { put_err(sh, rc); return; }

    const ATFS_FileEntry *e = atfs_entry(sh->fs, id);
    if (e && !(e->flags & ATFS_FLAG_DIR)) {
        put_u64_pad(sh, e->size, 14); w(sh, "  "); w(sh, e->name); w(sh, "\n");
        return;
    }
    char path[ATFS_MAX_PATH];
    if (atfs_getpath(sh->fs, id, path, sizeof path) == ATFS_OK) {
        w(sh, "\n Dizin: "); w(sh, path); w(sh, "\n\n");
    }
    dir_ctx c = { sh, 0, 0, 0 };
    atfs_list(sh->fs, id, dir_cb, &c);
    w(sh, "\n "); put_u64(sh, (uint64_t)c.files); w(sh, " dosya ("); put_u64(sh, c.bytes);
    w(sh, " bayt), "); put_u64(sh, (uint64_t)c.dirs); w(sh, " dizin\n ");
    put_u64(sh, sh->fs->sb.free_blocks * (ATFS_BLOCK_SIZE / 1024));
    w(sh, " KB bos alan\n\n");
}

static void cmd_cd(atfs_shell *sh, const char *arg) {
    char path[ATFS_MAX_PATH];
    if (!arg) {
        if (atfs_getpath(sh->fs, sh->cwd, path, sizeof path) == ATFS_OK) { w(sh, path); w(sh, "\n"); }
        return;
    }
    atfs_id id;
    int rc = atfs_lookup(sh->fs, sh->cwd, arg, &id);
    if (rc) { put_err(sh, rc); return; }
    const ATFS_FileEntry *e = atfs_entry(sh->fs, id);
    if (e && !(e->flags & ATFS_FLAG_DIR)) { put_err(sh, ATFS_E_NOTDIR); return; }
    sh->cwd = id;
}

static void cmd_type(atfs_shell *sh, const char *arg) {
    atfs_id id;
    int rc = atfs_lookup(sh->fs, sh->cwd, arg, &id);
    if (rc) { put_err(sh, rc); return; }
    const ATFS_FileEntry *e = atfs_entry(sh->fs, id);
    if (!e || (e->flags & ATFS_FLAG_DIR)) { put_err(sh, ATFS_E_ISDIR); return; }

    uint64_t n = 0;
    rc = atfs_read(sh->fs, sh->cwd, arg, sh->buf, ATFS_SHELL_BUF, &n);
    if (rc) { put_err(sh, rc); return; }
    sh->buf[n] = 0;
    for (uint64_t i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)sh->buf[i];
        if (ch == 0 || (ch < 32 && ch != '\n' && ch != '\r' && ch != '\t')) sh->buf[i] = '.';
    }
    w(sh, sh->buf);
    if (n == 0 || sh->buf[n - 1] != '\n') w(sh, "\n");
    if (e->size > n) w(sh, "... (dosya buyuk, ilk kisim gosterildi)\n");
}

static void cmd_redirect(atfs_shell *sh, char *rest, int force_append) {
    char *gt = rest;
    while (*gt && *gt != '>') gt++;
    if (!*gt) {
        if (force_append) { w(sh, "Kullanim: append <yazi> >> <dosya>\n"); return; }
        w(sh, rest); w(sh, "\n"); return;
    }
    int append = force_append;
    char *after = gt + 1;
    if (*after == '>') { append = 1; after++; }

    *gt = 0;
    char *text = rest;
    trim_end(text);
    char *path = skip_sp(after);
    trim_end(path);
    fixslash(path);
    if (!*path) { w(sh, append ? "Kullanim: append <yazi> >> <dosya>\n"
                               : "Kullanim: echo yazi > dosya\n"); return; }

    size_t len = sl(text);
    if (len) { text[len] = '\n'; len++; }
    else if (append) { w(sh, "Kullanim: append <yazi> >> <dosya>\n"); return; }

    int rc = atfs_write(sh->fs, sh->cwd, path, text, len, append);
    if (rc) put_err(sh, rc);
}

static int count_children(atfs_shell *sh, atfs_id dir) {
    int cnt = 0;
    for (int i = 0; i < ATFS_MAX_FILES; i++) {
        const ATFS_FileEntry *x = atfs_entry(sh->fs, (atfs_id)i);
        if (x && (x->flags & ATFS_FLAG_USED) && x->parent == dir) cnt++;
    }
    return cnt;
}

static void cmd_info(atfs_shell *sh, const char *arg) {
    atfs_id id;
    int rc = atfs_lookup(sh->fs, sh->cwd, arg ? arg : ".", &id);
    if (rc) { put_err(sh, rc); return; }
    char path[ATFS_MAX_PATH];
    w(sh, "\n  Yol         : ");
    if (atfs_getpath(sh->fs, id, path, sizeof path) == ATFS_OK) w(sh, path); else w(sh, "?");
    w(sh, "\n");

    const ATFS_FileEntry *e = atfs_entry(sh->fs, id);
    if (!e) {
        w(sh, "  Tur         : Dizin (kok)\n  Icerik      : ");
        put_u64(sh, (uint64_t)count_children(sh, id)); w(sh, " oge\n\n");
        return;
    }
    int isdir = (e->flags & ATFS_FLAG_DIR) != 0;
    w(sh, "  Tur         : "); w(sh, isdir ? "Dizin\n" : "Dosya\n");
    if (isdir) {
        w(sh, "  Icerik      : "); put_u64(sh, (uint64_t)count_children(sh, id)); w(sh, " oge\n");
    } else {
        w(sh, "  Boyut       : "); put_u64(sh, e->size); w(sh, " bayt\n");
        w(sh, "  Bloklar     : ");
        if (e->block_count) {
            put_u64(sh, e->start_block); w(sh, " - "); put_u64(sh, e->start_block + e->block_count - 1);
            w(sh, "  ("); put_u64(sh, e->block_count); w(sh, " blok x ");
            put_u64(sh, ATFS_BLOCK_SIZE); w(sh, " bayt)\n");
        } else {
            w(sh, "yok (bos dosya)\n");
        }
    }
    w(sh, "  Olusturma   : "); put_time(sh, e->created_at, 1);  w(sh, "\n");
    w(sh, "  Degistirme  : "); put_time(sh, e->modified_at, 1); w(sh, "\n\n");
}

static void cmd_fsck(atfs_shell *sh, int fix) {
    int rc = atfs_fsck(sh->fs, fix);
    if (rc < 0) { put_err(sh, rc); return; }
    const ATFS_FsckReport *R = &sh->fs->fsck;

    w(sh, fix ? "\nATFS fsck (onarim modu)\n" : "\nATFS fsck (salt kontrol)\n");
    w(sh, "  Kayitlar          : "); put_u64(sh, R->files); w(sh, " dosya, ");
    put_u64(sh, R->dirs); w(sh, " dizin, "); put_u64(sh, R->used_blocks); w(sh, " blok kullanimda\n");
    if (R->crc_mismatch)    w(sh, "  [!] Kayit tablosu CRC32 uyusmuyor\n");
    if (R->bad_names)       { w(sh, "  [!] Gecersiz isim            : "); put_u64(sh, R->bad_names); w(sh, "\n"); }
    if (R->bad_parents)     { w(sh, "  [!] Bozuk ust dizin baglantisi: "); put_u64(sh, R->bad_parents); w(sh, "\n"); }
    if (R->bad_sizes)       { w(sh, "  [!] Boyut/blok uyumsuzlugu   : "); put_u64(sh, R->bad_sizes); w(sh, "\n"); }
    if (R->bad_ranges)      { w(sh, "  [!] Gecersiz blok araligi    : "); put_u64(sh, R->bad_ranges); w(sh, "\n"); }
    if (R->overlaps)        { w(sh, "  [!] Cakisan bloklar (elle duzelt): "); put_u64(sh, R->overlaps); w(sh, "\n"); }
    if (R->orphan_blocks)   { w(sh, "  [!] Yetim blok               : "); put_u64(sh, R->orphan_blocks); w(sh, "\n"); }
    if (R->unmarked_blocks) { w(sh, "  [!] Kullanilip bos isaretli blok: "); put_u64(sh, R->unmarked_blocks); w(sh, "\n"); }
    if (R->free_mismatch)   w(sh, "  [!] Bos blok sayaci yanlis\n");

    if (!R->problems) { w(sh, "  Sorun bulunamadi.\n\n"); return; }
    w(sh, "  Toplam sorun: "); put_u64(sh, R->problems);
    if (fix) {
        w(sh, ", onarilan: "); put_u64(sh, R->fixed);
        if (R->problems > R->fixed) { w(sh, ", kalan: "); put_u64(sh, R->problems - R->fixed); }
        w(sh, "\n\n");
    } else {
        w(sh, "\n  Onarmak icin: fsck /f\n\n");
    }
}

static void cmd_help(atfs_shell *sh) {
    w(sh,
      "\nKomutlar:\n"
      "  dir | ls [yol]         dizin icerigini listele\n"
      "  cd [yol]               dizin degistir (yolsuz: konumu goster)\n"
      "  pwd                    bulunulan dizini goster\n"
      "  mkdir | md <yol>       dizin olustur\n"
      "  rmdir | rd <yol>       bos dizini sil\n"
      "  del | rm <yol>         dosya sil\n"
      "  type | cat <yol>       dosya icerigini goster\n"
      "  echo <yazi> > <yol>    dosyaya yaz (varsa ustune)\n"
      "  echo <yazi> >> <yol>   dosyanin sonuna ekle\n"
      "  append <yazi> >> <yol> dosyanin sonuna ekle (yoksa olusturur)\n"
      "  cp | copy <kaynak> <hedef>   dosya veya dizini (icindekilerle) kopyala\n"
      "  ren | mv <kaynak> <hedef>    yeniden adlandir / tasi\n"
      "  info <yol>             boyut, blok araligi ve tarih bilgisi\n"
      "  fsck [/f]              disk kontrolu (/f: bulunan sorunlari onar)\n"
      "  df                     bos alan\n"
      "  cls | clear            ekrani temizle\n"
      "  help                   bu liste\n"
      "  exit | quit            cik\n\n"
      "Yollar: /mutlak, goreli, . ve .. desteklenir ('\\' da '/' sayilir).\n\n");
}
void atfs_shell_init(atfs_shell *sh, atfs_t *fs, void (*write)(const char *), void (*clear)(void)) {
    sh->fs = fs; sh->cwd = ATFS_ROOT; sh->write = write; sh->clear = clear; sh->quit = 0;
}

void atfs_shell_prompt(atfs_shell *sh) {
    char path[ATFS_MAX_PATH];
    w(sh, "ATFS:");
    if (atfs_getpath(sh->fs, sh->cwd, path, sizeof path) == ATFS_OK) w(sh, path);
    w(sh, "> ");
}

void atfs_shell_exec(atfs_shell *sh, char *line) {
    trim_end(line);
    char *p = line;
    char *cmd = next_tok(&p);
    if (!cmd) return;

    if (ieq(cmd, "echo"))   { cmd_redirect(sh, skip_sp(p), 0); return; }
    if (ieq(cmd, "append")) { cmd_redirect(sh, skip_sp(p), 1); return; }

    char *a1 = next_tok(&p);
    char *a2 = next_tok(&p);
    if (a1) fixslash(a1);
    if (a2) fixslash(a2);
    int rc;

    if      (ieq(cmd, "dir") || ieq(cmd, "ls"))      cmd_dir(sh, a1);
    else if (ieq(cmd, "cd") || ieq(cmd, "chdir"))    cmd_cd(sh, a1);
    else if (ieq(cmd, "pwd"))                        cmd_cd(sh, NULL);
    else if (ieq(cmd, "mkdir") || ieq(cmd, "md")) {
        if (!a1) w(sh, "Kullanim: mkdir <yol>\n");
        else if ((rc = atfs_mkdir(sh->fs, sh->cwd, a1))) put_err(sh, rc);
    }
    else if (ieq(cmd, "rmdir") || ieq(cmd, "rd")) {
        if (!a1) w(sh, "Kullanim: rmdir <yol>\n");
        else if ((rc = atfs_rmdir(sh->fs, sh->cwd, a1))) put_err(sh, rc);
    }
    else if (ieq(cmd, "del") || ieq(cmd, "rm") || ieq(cmd, "erase")) {
        if (!a1) w(sh, "Kullanim: del <yol>\n");
        else if ((rc = atfs_delete(sh->fs, sh->cwd, a1))) put_err(sh, rc);
    }
    else if (ieq(cmd, "type") || ieq(cmd, "cat")) {
        if (!a1) w(sh, "Kullanim: type <yol>\n"); else cmd_type(sh, a1);
    }
    else if (ieq(cmd, "cp") || ieq(cmd, "copy")) {
        if (!a1 || !a2) w(sh, "Kullanim: cp <kaynak> <hedef>\n");
        else if ((rc = atfs_copy(sh->fs, sh->cwd, a1, a2))) put_err(sh, rc);
    }
    else if (ieq(cmd, "ren") || ieq(cmd, "rename") || ieq(cmd, "mv") || ieq(cmd, "move")) {
        if (!a1 || !a2) w(sh, "Kullanim: ren <kaynak> <hedef>\n");
        else if ((rc = atfs_rename(sh->fs, sh->cwd, a1, a2))) put_err(sh, rc);
    }
    else if (ieq(cmd, "info") || ieq(cmd, "stat"))   cmd_info(sh, a1);
    else if (ieq(cmd, "fsck") || ieq(cmd, "chkdsk")) {
        int fix = a1 && (ieq(a1, "/f") || ieq(a1, "-f") || ieq(a1, "fix"));
        if (a1 && !fix) w(sh, "Kullanim: fsck [/f]\n"); else cmd_fsck(sh, fix);
    }
    else if (ieq(cmd, "df") || ieq(cmd, "free")) {
        put_u64(sh, sh->fs->sb.free_blocks * (ATFS_BLOCK_SIZE / 1024)); w(sh, " KB bos / ");
        put_u64(sh, sh->fs->sb.total_blocks * (ATFS_BLOCK_SIZE / 1024)); w(sh, " KB toplam\n");
    }
    else if (ieq(cmd, "cls") || ieq(cmd, "clear"))   { if (sh->clear) sh->clear(); }
    else if (ieq(cmd, "help") || ieq(cmd, "?"))      cmd_help(sh);
    else if (ieq(cmd, "exit") || ieq(cmd, "quit"))   sh->quit = 1;
    else { w(sh, "Bilinmeyen komut: "); w(sh, cmd); w(sh, "  ('help' yaz)\n"); }
}
