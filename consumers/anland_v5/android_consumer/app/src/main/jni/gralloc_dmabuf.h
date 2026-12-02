/* SPDX-License-Identifier: GPL-3.0-only
 * Pixel-fd selection adapted from Linuxhub wd/wd_bridge.c (056b4359a73a)
 * and HuskWD host/wd/present.rs (e79fb5dd09fb), derived from Anland.
 */
#ifndef ANLAND_GRALLOC_DMABUF_H
#define ANLAND_GRALLOC_DMABUF_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "anw_hidden.h"

static inline bool anw_is_dmabuf_link(const char *link)
{
    return strncmp(link, "/dmabuf", 7) == 0 ||
           strncmp(link, "anon_inode:dmabuf", 17) == 0 ||
           strncmp(link, "anon_inode:[dmabuf]", 19) == 0;
}

/* Qualcomm normally exports a single pixel fd at data[0] (zero-overhead fast
 * path, no procfs probe). MediaTek gralloc4 exports multiple fds where
 * gralloc_extra metadata may live at data[0] (as anon_inode:gralloc_extra or
 * even a small 4-64 KiB dmabuf) while the multi-MB pixel dma-buf is at another
 * slot. Probe link names and fstat() sizes so metadata dmabufs are skipped.
 * The result is borrowed; the caller must dup it before retaining ownership. */
static inline int anw_pixel_fd_ex(const native_handle_t *handle,
                                  uint64_t min_bytes, int *out_slot)
{
    if (out_slot)
        *out_slot = -1;
    if (!handle || handle->numFds < 1)
        return -1;

    /* Single-fd fast path (Qualcomm / standard gralloc): avoid procfs syscalls. */
    if (handle->numFds == 1) {
        if (handle->data[0] < 0)
            return -1;
        if (out_slot)
            *out_slot = 0;
        return handle->data[0];
    }

    int best_dmabuf_fd = -1, best_dmabuf_slot = -1;
    uint64_t best_dmabuf_sz = 0;
    bool best_dmabuf_meets_min = false;

    int best_sized_fd = -1, best_sized_slot = -1;
    uint64_t best_sized_sz = 0;

    for (int i = 0; i < handle->numFds; i++) {
        int fd = handle->data[i];
        if (fd < 0)
            continue;

        struct stat st;
        uint64_t sz = (fstat(fd, &st) == 0 && st.st_size > 0) ? (uint64_t)st.st_size : 0;

        char path[64], link[256];
        snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
        ssize_t n = readlink(path, link, sizeof(link) - 1);
        bool is_dmabuf = false;
        if (n > 0) {
            link[n] = '\0';
            is_dmabuf = anw_is_dmabuf_link(link);
        }

        if (is_dmabuf) {
            bool meets_min = (min_bytes > 0 && sz >= min_bytes);
            if (best_dmabuf_fd < 0 ||
                (meets_min && !best_dmabuf_meets_min) ||
                (meets_min == best_dmabuf_meets_min && sz > best_dmabuf_sz)) {
                best_dmabuf_fd = fd;
                best_dmabuf_slot = i;
                best_dmabuf_sz = sz;
                best_dmabuf_meets_min = meets_min;
            }
        } else if (min_bytes > 0 && sz >= min_bytes && sz > best_sized_sz) {
            best_sized_fd = fd;
            best_sized_slot = i;
            best_sized_sz = sz;
        }
    }

    if (best_dmabuf_fd >= 0) {
        if (out_slot)
            *out_slot = best_dmabuf_slot;
        return best_dmabuf_fd;
    }
    if (best_sized_fd >= 0) {
        if (out_slot)
            *out_slot = best_sized_slot;
        return best_sized_fd;
    }
    if (handle->data[1] >= 0) {
        if (out_slot)
            *out_slot = 1;
        return handle->data[1];
    }
    if (handle->data[0] >= 0) {
        if (out_slot)
            *out_slot = 0;
        return handle->data[0];
    }
    return -1;
}

static inline int anw_pixel_fd(const native_handle_t *handle)
{
    return anw_pixel_fd_ex(handle, 0, NULL);
}

/* A queue may recycle its ANativeWindowBuffer wrapper or re-import the same
 * dma-buf under a different fd. The consumer's owned dup keeps this inode alive
 * until cleanup; neither the wrapper address nor a borrowed fd number does. */
static inline int anw_dmabuf_index(const struct stat *buffers, int count,
                                   const struct stat *buffer)
{
    for (int i = 0; i < count; i++) {
        if (buffers[i].st_dev == buffer->st_dev &&
            buffers[i].st_ino == buffer->st_ino)
            return i;
    }
    return -1;
}

#endif
