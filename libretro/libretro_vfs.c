/* The frontend's files as stdio streams: a path that only the frontend can
 * open (Android's storage access hands over "saf://..." paths) is opened
 * through its VFS and wrapped in a FILE, so Xenia reads it as any other
 * (xe::filesystem::open_file_hook). fopencookie on glibc, funopen on
 * Android (bionic has it at every API level; funopen64 only from 24) and
 * Apple's libc. Windows has neither, and no such paths: there the hook is
 * not set. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "libretro_vfs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

static struct retro_vfs_interface *vfs;

#if !defined(_WIN32)
static unsigned vfs_mode(const char *mode) {
    const int plus = strchr(mode, '+') != NULL;
    if (mode[0] == 'r') return plus ? RETRO_VFS_FILE_ACCESS_READ_WRITE | RETRO_VFS_FILE_ACCESS_UPDATE_EXISTING : RETRO_VFS_FILE_ACCESS_READ;
    if (mode[0] == 'a') return RETRO_VFS_FILE_ACCESS_READ_WRITE | RETRO_VFS_FILE_ACCESS_UPDATE_EXISTING;
    return plus ? RETRO_VFS_FILE_ACCESS_READ_WRITE : RETRO_VFS_FILE_ACCESS_WRITE;
}
/* RetroArch's seek returns 0, not the new position (libretro.h says the
 * position): the position is taken from tell, or stdio's own goes wrong
 * by the read-ahead and ftell gives -1. */
static int64_t vfs_seek_to(struct retro_vfs_file_handle *h, int64_t offset, int whence) {
    const int how = whence == SEEK_CUR ? RETRO_VFS_SEEK_POSITION_CURRENT :
                    whence == SEEK_END ? RETRO_VFS_SEEK_POSITION_END : RETRO_VFS_SEEK_POSITION_START;
    if (vfs->seek(h, offset, how) < 0) return -1;
    return vfs->tell(h);
}
#endif

#if defined(__ANDROID__) || defined(__APPLE__) || defined(__FreeBSD__)
static int cookie_read(void *c, char *buffer, int size) {
    const int64_t n = vfs->read(c, buffer, (uint64_t)size);
    return n < 0 ? -1 : (int)n;
}
static int cookie_write(void *c, const char *buffer, int size) {
    const int64_t n = vfs->write(c, buffer, (uint64_t)size);
    return n < 0 ? -1 : (int)n;
}
static fpos_t cookie_seek(void *c, fpos_t offset, int whence) {
    return (fpos_t)vfs_seek_to(c, (int64_t)offset, whence);
}
static int cookie_close(void *c) { return vfs->close(c); }
#elif !defined(_WIN32)
static ssize_t cookie_read(void *c, char *buffer, size_t size) {
    const int64_t n = vfs->read(c, buffer, size);
    return n < 0 ? -1 : (ssize_t)n;
}
static ssize_t cookie_write(void *c, const char *buffer, size_t size) {
    const int64_t n = vfs->write(c, buffer, size);
    return n < 0 ? 0 : (ssize_t)n;
}
#ifdef __GLIBC__
typedef off64_t cookie_off;
#else
typedef off_t cookie_off;      /* musl */
#endif
static int cookie_seek(void *c, cookie_off *offset, int whence) {
    const int64_t at = vfs_seek_to(c, (int64_t)*offset, whence);
    if (at < 0) return -1;
    *offset = (cookie_off)at;
    return 0;
}
static int cookie_close(void *c) { return vfs->close(c); }
#endif

#if !defined(_WIN32)
FILE *xenia_vfs_open(const char *path, const char *mode) {
    struct retro_vfs_file_handle *h = vfs->open(path, vfs_mode(mode), RETRO_VFS_FILE_ACCESS_HINT_NONE);
    if (!h) return NULL;
#if defined(__ANDROID__) || defined(__APPLE__) || defined(__FreeBSD__)
    FILE *f = funopen(h, cookie_read, cookie_write, cookie_seek, cookie_close);
#else
    cookie_io_functions_t io = {cookie_read, cookie_write, cookie_seek, cookie_close};
    FILE *f = fopencookie(h, mode, io);
#endif
    if (!f) vfs->close(h);
    return f;
}
#endif

#if !defined(_WIN32)
/* A file's size from the open file: VFS v3's stat gives it as 32 bits, and
 * disc images are bigger. -1 when it can't be opened. */
static int64_t vfs_file_size(const char *path) {
    struct retro_vfs_file_handle *h = vfs->open(path, RETRO_VFS_FILE_ACCESS_READ, RETRO_VFS_FILE_ACCESS_HINT_NONE);
    int64_t size;
    if (!h) return -1;
    size = vfs->size(h);
    vfs->close(h);
    return size;
}

bool xenia_vfs_stat(const char *path, bool *is_directory, uint64_t *size) {
    const int flags = vfs->stat(path, NULL);
    if (!(flags & RETRO_VFS_STAT_IS_VALID)) return false;
    *is_directory = (flags & RETRO_VFS_STAT_IS_DIRECTORY) != 0;
    *size = 0;
    if (!*is_directory) {
        const int64_t n = vfs_file_size(path);
        if (n > 0) *size = (uint64_t)n;
    }
    return true;
}

bool xenia_vfs_list(const char *path, void *context,
                    void (*entry)(void *context, const char *name, bool is_directory, uint64_t size)) {
    struct retro_vfs_dir_handle *dir = vfs->opendir(path, true);
    if (!dir) return false;
    while (vfs->readdir(dir)) {
        const char *name = vfs->dirent_get_name(dir);
        const bool is_directory = vfs->dirent_is_dir(dir);
        uint64_t size = 0;
        if (!name) continue;
        if (!is_directory) {
            /* path/name: a saf:// path takes a child's name after a slash */
            const size_t length = strlen(path) + 1 + strlen(name) + 1;
            char *child = (char *)malloc(length);
            if (child) {
                int64_t n;
                snprintf(child, length, "%s/%s", path, name);
                n = vfs_file_size(child);
                if (n > 0) size = (uint64_t)n;
                free(child);
            }
        }
        entry(context, name, is_directory, size);
    }
    vfs->closedir(dir);
    return true;
}
#endif

bool xenia_vfs_init(retro_environment_t environ_cb) {
    struct retro_vfs_interface_info info = {3, NULL};
    if (!environ_cb(RETRO_ENVIRONMENT_GET_VFS_INTERFACE, &info) || !info.iface) return false;
    vfs = info.iface;
#if defined(_WIN32)
    return false;
#else
    return true;
#endif
}
