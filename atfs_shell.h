// SPDX-License-Identifier: MIT OR GPL-2.0-only
// Copyright (c) 2026 Can Zone Studios
#ifndef ATFS_SHELL_H
#define ATFS_SHELL_H

#include "atfs.h"

#define ATFS_SHELL_BUF 8192

typedef struct atfs_shell {
    atfs_t  *fs;
    atfs_id  cwd;
    void   (*write)(const char *s);
    void   (*clear)(void);
    int      quit;
    char     buf[ATFS_SHELL_BUF + 1];
} atfs_shell;

void atfs_shell_init(atfs_shell *sh, atfs_t *fs, void (*write)(const char *), void (*clear)(void));
void atfs_shell_prompt(atfs_shell *sh);
void atfs_shell_exec(atfs_shell *sh, char *line);

#endif