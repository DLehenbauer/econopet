// SPDX-License-Identifier: CC0-1.0
// https://github.com/dlehenbauer/econopet

#include "pch.h"
#include "diag/scratch.h"

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include "sd/sd.h"

/** Ensure one directory exists on the mounted SD filesystem. */
static bool ensure_dir(const char* const path) {
    // Create the directory if absent, then validate an existing entry's type.
    if (mkdir(path, 0777) == 0) {
        return true;
    }
    if (errno != EEXIST) {
        return false;
    }
    struct stat info;
    return stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

bool diag_scratch_purge(char* const error_out, const size_t error_size) {
    // Treat an absent /tmp tree as already clean, while surfacing other stat errors or type conflicts.
    struct stat info;
    if (stat(DIAG_SCRATCH_DIR, &info) != 0) {
        if (errno == ENOENT) {
            return true;
        }
        snprintf(error_out, error_size, "could not inspect '%s' (errno %d)", DIAG_SCRATCH_DIR, errno);
        return false;
    }
    if (!S_ISDIR(info.st_mode)) {
        snprintf(error_out, error_size, "'%s' is not a directory", DIAG_SCRATCH_DIR);
        return false;
    }

    // Reopen after each mutation so traversal needs only one bounded path and one directory handle.
    char path[SD_PATH_MAX] = DIAG_SCRATCH_DIR;
    while (true) {
        DIR* const directory = opendir(path);
        if (directory == NULL) {
            snprintf(error_out, error_size, "could not open '%s' (errno %d)", path, errno);
            return false;
        }
        const struct dirent* entry;
        do {
            errno = 0;
            entry = readdir(directory);
        } while (entry != NULL && (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0));

        // Copy the selected entry before closing its owner, preserving the first error.
        bool ok = true;
        const bool has_child = entry != NULL;
        const bool descend = has_child && entry->d_type == DT_DIR;
        if (has_child) {
            const size_t length = strlen(path);
            const int added = snprintf(path + length, sizeof(path) - length, "/%s", entry->d_name);
            if (added < 0 || (size_t)added >= sizeof(path) - length) {
                snprintf(error_out, error_size, "scratch path exceeds %u bytes", (unsigned)sizeof(path) - 1u);
                ok = false;
            }
        } else if (errno != 0) {
            snprintf(error_out, error_size, "could not read '%s' (errno %d)", path, errno);
            ok = false;
        }
        if (closedir(directory) != 0 && ok) {
            snprintf(error_out, error_size, "could not close scratch directory (errno %d)", errno);
            ok = false;
        }
        if (!ok) {
            return false;
        }

        // Descend only into directories reported by FAT, then remove each emptied directory on ascent.
        if (descend) {
            continue;
        }
        if ((has_child ? remove(path) : rmdir(path)) != 0) {
            snprintf(error_out, error_size, "could not remove '%s' (errno %d)", path, errno);
            return false;
        }
        if (!has_child && strcmp(path, DIAG_SCRATCH_DIR) == 0) {
            return true;
        }
        *strrchr(path, '/') = '\0';
    }
}

bool diag_scratch_ensure_dir(char* const error_out, const size_t error_size) {
    // Create /tmp if absent, or verify that an existing entry is a directory.
    if (!ensure_dir(DIAG_SCRATCH_DIR)) {
        snprintf(error_out, error_size, "could not create '%s' (errno %d)", DIAG_SCRATCH_DIR, errno);
        return false;
    }
    return true;
}
