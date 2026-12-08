// SPDX-License-Identifier: MIT OR GPL-2.0-only
// Copyright (c) 2026 Can Zone Studios
#ifndef _WIN32
  #define _FILE_OFFSET_BITS 64
  #define _POSIX_C_SOURCE 200809L
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include <time.h>
#include "atfs.h"
#include "atfs_shell.h"

#ifdef _WIN32
  #define SEEK64 _fseeki64
  #define TELL64 _ftelli64
#else
  #define SEEK64 fseeko
  #define TELL64 ftello
#endif

#define DISK_FILE "virtual_disk.img"
#define MAX_OPS   64

static int host_read(void *ctx, uint64_t lba, void *buf) {
    FILE *f = ctx;
    if (SEEK64(f, (long long)(lba * ATFS_BLOCK_SIZE), SEEK_SET)) return -1;
    return fread(buf, ATFS_BLOCK_SIZE, 1, f) == 1 ? 0 : -1;
}
static int host_write(void *ctx, uint64_t lba, const void *buf) {
    FILE *f = ctx;
    if (SEEK64(f, (long long)(lba * ATFS_BLOCK_SIZE), SEEK_SET)) return -1;
    if (fwrite(buf, ATFS_BLOCK_SIZE, 1, f) != 1) return -1;
    return fflush(f) ? -1 : 0;
}
static uint64_t host_now(void) { return (uint64_t)time(NULL); }

static void out_write(const char *s) { fputs(s, stdout); }
static void out_clear(void) {
#ifdef _WIN32
    system("cls");
#else
    fputs("\x1b[2J\x1b[H", stdout);
#endif
}

static atfs_t     fs;
static atfs_shell sh;

static void run(const char *line) {
    char tmp[256];
    strncpy(tmp, line, sizeof tmp - 1); tmp[sizeof tmp - 1] = 0;
    atfs_shell_prompt(&sh); printf("%s\n", line);
    atfs_shell_exec(&sh, tmp);
}
static const char *base_name(const char *p) {
    const char *b = p;
    for (; *p; p++) if (*p == '/' || *p == '\\') b = p + 1;
    return b;
}
static int norm_path(const char *in, char *out, size_t cap) {
    size_t n = 0;
    if (in[0] != '/' && in[0] != '\\') { if (cap < 2) return -1; out[n++] = '/'; }
    for (; *in; in++) {
        if (n + 1 >= cap) return -1;
        out[n++] = (*in == '\\') ? '/' : *in;
    }
    out[n] = 0;
    return 0;
}
static int make_parents(const char *path) {
    char tmp[ATFS_MAX_PATH];
    for (size_t i = 1; path[i]; i++) {
        if (path[i] != '/') continue;
        memcpy(tmp, path, i); tmp[i] = 0;
        int r = atfs_mkdir(&fs, ATFS_ROOT, tmp);
        if (r && r != ATFS_E_EXIST && r != ATFS_E_INVAL) return r;
    }
    return 0;
}

static int do_import(const char *pcfile, const char *apath) {
    FILE *in = fopen(pcfile, "rb");
    if (!in) { printf("Hata: PC dosyasi acilamadi: %s\n", pcfile); return 1; }
    SEEK64(in, 0, SEEK_END);
    long long sz = TELL64(in);
    SEEK64(in, 0, SEEK_SET);
    if (sz < 0 || (unsigned long long)sz > (unsigned long long)SIZE_MAX - 1) {
        printf("Hata: dosya boyutu okunamadi/cok buyuk: %s\n", pcfile); fclose(in); return 1;
    }
    uint64_t size = (uint64_t)sz;
    if (size > fs.sb.free_blocks * ATFS_BLOCK_SIZE) {
        printf("Hata: %s\n", atfs_strerror(ATFS_E_NOSPC)); fclose(in); return 1;
    }
    uint8_t *buf = malloc(size ? (size_t)size : 1);
    if (!buf) { puts("Hata: bellek yetersiz (dosya bellege okunur)"); fclose(in); return 1; }
    if (size && fread(buf, 1, (size_t)size, in) != (size_t)size) {
        printf("Hata: PC dosyasi okunamadi: %s\n", pcfile); free(buf); fclose(in); return 1;
    }
    fclose(in);

    char target[ATFS_MAX_PATH];
    if (norm_path(apath, target, sizeof target)) { puts("Hata: ATFS yolu cok uzun"); free(buf); return 1; }

    atfs_id id; const ATFS_FileEntry *e;
    int is_dir = (target[strlen(target) - 1] == '/');
    if (!is_dir && atfs_lookup(&fs, ATFS_ROOT, target, &id) == ATFS_OK &&
        ((e = atfs_entry(&fs, id)) == NULL || (e->flags & ATFS_FLAG_DIR))) is_dir = 1;
    if (is_dir) {
        size_t n = strlen(target);
        if (target[n - 1] != '/') target[n++] = '/';
        const char *bn = base_name(pcfile);
        if (n + strlen(bn) + 1 > sizeof target) { puts("Hata: ATFS yolu cok uzun"); free(buf); return 1; }
        strcpy(target + n, bn);
    }

    int r = make_parents(target);
    if (!r) r = atfs_write(&fs, ATFS_ROOT, target, buf, size, 0);
    free(buf);
    if (r) { printf("Hata: %s (%s)\n", atfs_strerror(r), target); return 1; }
    printf("[ATFS] iceri aktarildi: %s -> %s (%" PRIu64 " bayt)\n", pcfile, target, size);
    return 0;
}

static int do_export(const char *apath, const char *pcfile) {
    char target[ATFS_MAX_PATH];
    if (norm_path(apath, target, sizeof target)) { puts("Hata: ATFS yolu cok uzun"); return 1; }
    atfs_id id;
    int r = atfs_lookup(&fs, ATFS_ROOT, target, &id);
    if (r) { printf("Hata: %s (%s)\n", atfs_strerror(r), target); return 1; }
    const ATFS_FileEntry *e = atfs_entry(&fs, id);
    if (!e || (e->flags & ATFS_FLAG_DIR)) { printf("Hata: %s (%s)\n", atfs_strerror(ATFS_E_ISDIR), target); return 1; }
    if (e->size > (uint64_t)SIZE_MAX - 1) { puts("Hata: dosya cok buyuk"); return 1; }

    uint64_t size = e->size, got = 0;
    uint8_t *buf = malloc(size ? (size_t)size : 1);
    if (!buf) { puts("Hata: bellek yetersiz"); return 1; }
    r = atfs_read(&fs, ATFS_ROOT, target, buf, size, &got);
    if (r || got != size) { printf("Hata: %s\n", atfs_strerror(r ? r : ATFS_E_IO)); free(buf); return 1; }

    FILE *out = fopen(pcfile, "wb");
    if (!out) { printf("Hata: PC dosyasi olusturulamadi: %s\n", pcfile); free(buf); return 1; }
    int ok = (size == 0) || fwrite(buf, 1, (size_t)size, out) == (size_t)size;
    ok = (fclose(out) == 0) && ok;
    free(buf);
    if (!ok) { printf("Hata: PC dosyasina yazilamadi: %s\n", pcfile); return 1; }
    printf("[ATFS] disari aktarildi: %s -> %s (%" PRIu64 " bayt)\n", target, pcfile, size);
    return 0;
}
static void demo(atfs_dev *dev) {
    static const char *script[] = {
        "mkdir docs", "mkdir docs\\sub", "cd docs",
        "echo Merhaba ATFS > hello.txt", "type hello.txt",
        "echo ikinci dosya > sub/not.txt",
        "dir", "cd sub", "pwd", "cd ../..", "pwd",
        "ren docs/hello.txt docs/sub/hi.txt",
        "ren docs/sub docs/projeler",
        "dir /docs", "dir /docs/projeler",
        "rmdir docs",
        "del docs",
        "del nope.txt",
        "mkdir docs",
        "type docs",
        "ren docs docs/projeler",
        "cd docs", "rmdir .",
        "cd /",
        "echo satir1 > log.txt", "append satir2 >> log.txt", "echo satir3 >> log.txt",
        "type log.txt", "info log.txt",
        "echo yeni icerik > log.txt", "type log.txt",
        "cp log.txt kopya.txt", "type kopya.txt",
        "cp log.txt docs",
        "cp docs yedek",
        "cp docs docs/projeler",
        "cp kopya.txt log.txt",
        "cp nope.txt x.txt",
        "dir /yedek", "dir /yedek/projeler", "info /yedek", "info /",
        "fsck",
        "del docs/projeler/not.txt", "del docs/projeler/hi.txt", "del docs/log.txt",
        "rmdir docs/projeler", "rmdir docs", "dir", "df", "fsck", NULL
    };
    for (int i = 0; script[i]; i++) run(script[i]);

    puts("\n--- remount (kalicilik testi) ---");
    run("echo kalici mi > kalici.txt");
    run("mkdir sistem");
    if (atfs_mount(&fs, dev)) { puts("remount HATASI"); return; }
    sh.cwd = ATFS_ROOT;
    run("dir"); run("type kalici.txt"); run("fsck");
}

static void usage(void) {
    puts("Kullanim: atfs_test [--format] [--size MB] [--demo] [--shell]\n"
         "                    [--import <pc_dosyasi> <atfs_yolu>]...\n"
         "                    [--export <atfs_yolu> <pc_dosyasi>]...\n"
         "                    [--fsck | --fsck-fix]");
}

typedef struct { int kind; const char *a, *b; } op_t;

int main(int argc, char **argv) {
    int do_format = 0, do_demo = 0, want_shell = 0;
    uint64_t size_mb = 100;
    op_t ops[MAX_OPS]; int nops = 0;

    for (int i = 1; i < argc; i++) {
        if      (!strcmp(argv[i], "--format")) do_format = 1;
        else if (!strcmp(argv[i], "--demo"))   { do_demo = 1; do_format = 1; }
        else if (!strcmp(argv[i], "--shell"))  want_shell = 1;
        else if (!strcmp(argv[i], "--size") && i + 1 < argc) size_mb = strtoull(argv[++i], NULL, 10);
        else if ((!strcmp(argv[i], "--import") || !strcmp(argv[i], "--export")) && i + 2 < argc) {
            if (nops >= MAX_OPS) { puts("Cok fazla --import/--export"); return 1; }
            ops[nops].kind = !strcmp(argv[i], "--export");
            ops[nops].a = argv[i + 1]; ops[nops].b = argv[i + 2];
            nops++; i += 2;
        }
        else if (!strcmp(argv[i], "--fsck") || !strcmp(argv[i], "--fsck-fix")) {
            if (nops >= MAX_OPS) { puts("Cok fazla islem"); return 1; }
            ops[nops].kind = argv[i][6] ? 3 : 2; ops[nops].a = ops[nops].b = NULL; nops++;
        }
        else { printf("Gecersiz parametre: %s\n", argv[i]); usage(); return 1; }
    }

    int fresh = 0;
    FILE *f = do_demo ? NULL : fopen(DISK_FILE, "rb+");
    if (!f) {
        f = fopen(DISK_FILE, "wb+");
        if (!f) { puts("Disk dosyasi olusturulamadi"); return 1; }
        SEEK64(f, (long long)(size_mb * 1024 * 1024 - 1), SEEK_SET);
        fputc(0, f); fflush(f);
        fresh = 1;
    }
    SEEK64(f, 0, SEEK_END);
    uint64_t bytes = (uint64_t)TELL64(f);

    atfs_dev dev = { host_read, host_write, bytes / ATFS_BLOCK_SIZE, f };
    atfs_set_clock(&fs, host_now);

    if (fresh || do_format) {
        int r = atfs_format(&fs, &dev);
        if (r) { printf("Format hatasi: %s\n", atfs_strerror(r)); fclose(f); return 1; }
        printf("[ATFS] %" PRIu64 " MB disk bicimlendirildi.\n", bytes / 1024 / 1024);
    }
    int r = atfs_mount(&fs, &dev);
    if (r == ATFS_E_TCRC) {
        printf("UYARI: %s\n", atfs_strerror(r));
        puts("       Disk salt-okunur yuklendi. Onarmak icin: kabukta 'fsck /f' veya --fsck-fix");
    } else if (r) {
        printf("Mount hatasi: %s\n", atfs_strerror(r));
        fclose(f);
        return 1;
    }

    atfs_shell_init(&sh, &fs, out_write, out_clear);

    if (do_demo) { demo(&dev); fclose(f); return 0; }

    int rc = 0;
    for (int i = 0; i < nops && !rc; i++) {
        switch (ops[i].kind) {
        case 0: rc = do_import(ops[i].a, ops[i].b); break;
        case 1: rc = do_export(ops[i].a, ops[i].b); break;
        default: run(ops[i].kind == 3 ? "fsck /f" : "fsck"); break;
        }
    }
    if (nops && !want_shell) { fclose(f); return rc; }

    puts("ATFS (Amazing Technology File System) - komutlari ogrenmek icin 'help' yaz, 'exit' veya 'quit' ile cik.\n");
    char line[256];
    while (!sh.quit) {
        atfs_shell_prompt(&sh);
        fflush(stdout);
        if (!fgets(line, sizeof line, stdin)) break;
        atfs_shell_exec(&sh, line);
    }
    fclose(f);
    return rc;
}