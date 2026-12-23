/* The frontend's VFS for the paths only it can open (libretro_vfs.c). */
#ifndef XENIA_LIBRETRO_VFS_H
#define XENIA_LIBRETRO_VFS_H
#include <stdbool.h>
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
#endif

#ifdef __cplusplus
}
#endif

#endif
