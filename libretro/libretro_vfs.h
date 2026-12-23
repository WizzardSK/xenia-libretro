/* The frontend's VFS for the paths only it can open (libretro_vfs.c). */
#ifndef XENIA_LIBRETRO_VFS_H
#define XENIA_LIBRETRO_VFS_H
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "libretro.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Asks the frontend for its VFS (version 3): true where stdio can wrap it,
 * and xenia_vfs_open then opens a "scheme://" path through it. */
bool xenia_vfs_init(retro_environment_t environ_cb);
#if !defined(_WIN32)
FILE *xenia_vfs_open(const char *path, const char *mode);
/* xe::filesystem::FrontendFileSystem's stat and list, through the VFS */
bool xenia_vfs_stat(const char *path, bool *is_directory, uint64_t *size);
bool xenia_vfs_list(const char *path, void *context,
                    void (*entry)(void *context, const char *name, bool is_directory, uint64_t size));
#endif

#ifdef __cplusplus
}
#endif

#endif
