// SPDX-License-Identifier: MIT
// Host tests only: start from an empty storage folder (STORAGE_ROOT = build/fs).
#pragma once
#include <dirent.h>
#include <stdio.h>
#include <sys/stat.h>

/** Delete the plain files directly inside `dir` (nothing else). */
static void host_empty_dir(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        char path[512];
        struct stat st;
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) remove(path);
    }
    closedir(d);
}

static void host_fresh_storage(void)
{
    mkdir("build", 0755);
    mkdir("build/fs", 0755);
    host_empty_dir("build/fs/convos");
    host_empty_dir("build/fs");
}
