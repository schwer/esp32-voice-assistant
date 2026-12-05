// SPDX-License-Identifier: MIT
// Host tests only: start from an empty storage folder (STORAGE_ROOT = build/fs).
#pragma once
#include <dirent.h>
#include <stdio.h>
#include <sys/stat.h>

/** Delete the plain files directly inside `dir` (nothing else). Uses the directory
 *  entry's type rather than a separate stat(), so there is no check-then-use gap. */
static void host_empty_dir(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_type != DT_REG) continue;
        char path[512];
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        remove(path);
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
