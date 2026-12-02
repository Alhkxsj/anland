#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>

/* The test isolates the handle reader from Android APIs. The production
 * translation unit is also compiled against the real NDK during validation. */
#define ANW_HIDDEN_H
#define NATIVE_HANDLE_H_
typedef struct native_handle {
    int version, numFds, numInts;
    int data[4];
} native_handle_t;
#include "gralloc_dmabuf.h"

static const char *fd_links[512];
static unsigned checks;
static unsigned readlink_calls;
#define CHECK(x) do { assert(x); checks++; } while (0)

ssize_t __wrap_readlink(const char *path, char *out, size_t size)
{
    readlink_calls++;
    int fd = -1;
    if (sscanf(path, "/proc/self/fd/%d", &fd) != 1 ||
        fd < 0 || fd >= 512 || !fd_links[fd]) {
        errno = EACCES;
        return -1;
    }
    size_t n = strlen(fd_links[fd]);
    if (n > size)
        n = size;
    memcpy(out, fd_links[fd], n);
    return (ssize_t)n;
}

static void pixel_fd_cases(void)
{
    native_handle_t h = { .numFds = 0, .data = {11, 22, 33, 44} };
    CHECK(anw_pixel_fd(NULL) == -1);
    CHECK(anw_pixel_fd(&h) == -1);
    h.numFds = 1;
    readlink_calls = 0;
    int slot = -1;
    CHECK(anw_pixel_fd_ex(&h, 4096, &slot) == 11 && slot == 0);
    CHECK(readlink_calls == 0); /* Qualcomm single-fd fast path: zero procfs calls */
    fd_links[11] = "/dmabuf:qcom";
    CHECK(anw_pixel_fd(&h) == 11);
    h.numFds = 3;
    fd_links[11] = "anon_inode:gralloc_extra";
    fd_links[22] = "/dmabuf:mtk";
    fd_links[33] = "/dmabuf:other";
    CHECK(anw_pixel_fd(&h) == 22);
    fd_links[22] = "anon_inode:dmabuf";
    CHECK(anw_pixel_fd(&h) == 22);
    fd_links[22] = "anon_inode:[dmabuf]";
    CHECK(anw_pixel_fd(&h) == 22);
    fd_links[22] = "anon_inode:vendor_metadata";
    CHECK(anw_pixel_fd(&h) == 33); /* probe all fds before index fallback */
    fd_links[33] = NULL;
    CHECK(anw_pixel_fd(&h) == 22); /* MTK fallback */
    fd_links[11] = fd_links[22] = NULL;
    CHECK(anw_pixel_fd(&h) == 22); /* procfs denied */
    h.data[1] = -1;
    CHECK(anw_pixel_fd(&h) == 11);
    h.data[0] = -1;
    CHECK(anw_pixel_fd(&h) == -1);
    h.data[2] = 33;
    fd_links[33] = "/dmabuf:third";
    CHECK(anw_pixel_fd(&h) == 33);
    fd_links[33] = NULL;
}

static void identity_cases(void)
{
    /* memfds are synthetic stand-ins for inode identity; no GPU import here. */
    int a = memfd_create("slot-a", MFD_CLOEXEC);
    int b = memfd_create("slot-b", MFD_CLOEXEC);
    int c = memfd_create("unknown-slot", MFD_CLOEXEC);
    CHECK(a >= 0 && b >= 0 && c >= 0);
    int owned_a = dup(a), alias_a = dup(a);
    CHECK(owned_a >= 0 && alias_a >= 0);
    struct stat ids[2], candidate;
    CHECK(fstat(owned_a, &ids[0]) == 0 && fstat(b, &ids[1]) == 0);
    CHECK(fstat(alias_a, &candidate) == 0);
    CHECK(anw_dmabuf_index(ids, 2, &candidate) == 0);
    CHECK(anw_dmabuf_index(ids, 0, &candidate) == -1);
    CHECK(fstat(c, &candidate) == 0);
    CHECK(anw_dmabuf_index(ids, 2, &candidate) == -1);
    candidate = ids[0]; candidate.st_dev++;
    CHECK(anw_dmabuf_index(ids, 1, &candidate) == -1);

    /* Recycle one wrapper and then its borrowed fd number for another slot. */
    native_handle_t recycled = { .numFds = 1, .data = {a} };
    CHECK(fstat(anw_pixel_fd(&recycled), &candidate) == 0);
    CHECK(anw_dmabuf_index(ids, 2, &candidate) == 0);
    recycled.data[0] = b;
    CHECK(fstat(anw_pixel_fd(&recycled), &candidate) == 0);
    CHECK(anw_dmabuf_index(ids, 2, &candidate) == 1);
    CHECK(dup2(b, a) == a);
    recycled.data[0] = a;
    CHECK(fstat(anw_pixel_fd(&recycled), &candidate) == 0);
    CHECK(anw_dmabuf_index(ids, 2, &candidate) == 1);
    CHECK(fstat(owned_a, &candidate) == 0);
    CHECK(anw_dmabuf_index(ids, 2, &candidate) == 0);
    close(a); close(b); close(c); close(owned_a); close(alias_a);
}

static void mtk_dual_dmabuf_size_cases(void)
{
    /* MediaTek Dimensity gralloc4 can export both gralloc_extra metadata and
     * the pixel buffer as /dmabuf fds; size filtering must select the pixel
     * buffer regardless of slot order. */
    int meta = memfd_create("mtk-gralloc-extra", MFD_CLOEXEC);
    int pixel = memfd_create("mtk-pixel", MFD_CLOEXEC);
    CHECK(meta >= 0 && pixel >= 0 && meta < 512 && pixel < 512);
    CHECK(ftruncate(meta, 4096) == 0);
    CHECK(ftruncate(pixel, 262144) == 0);

    fd_links[meta] = "/dmabuf:gralloc_extra";
    fd_links[pixel] = "/dmabuf:mtk_pixel";

    int slot = -1;
    native_handle_t mtk = { .numFds = 2, .data = {meta, pixel} };
    CHECK(anw_pixel_fd_ex(&mtk, 65536, &slot) == pixel && slot == 1);
    CHECK(anw_pixel_fd_ex(&mtk, 0, &slot) == pixel && slot == 1);

    /* Reversed order: pixel at data[0], metadata at data[1]. */
    native_handle_t rev = { .numFds = 2, .data = {pixel, meta} };
    CHECK(anw_pixel_fd_ex(&rev, 65536, &slot) == pixel && slot == 0);

    /* Procfs denied: size check still identifies the real pixel fd. */
    fd_links[meta] = NULL;
    fd_links[pixel] = NULL;
    CHECK(anw_pixel_fd_ex(&mtk, 65536, &slot) == pixel && slot == 1);
    CHECK(anw_pixel_fd_ex(&rev, 65536, &slot) == pixel && slot == 0);

    close(meta);
    close(pixel);
}

int main(void)
{
    pixel_fd_cases();
    identity_cases();
    mtk_dual_dmabuf_size_cases();
    printf("gralloc dma-buf: %u checks passed (synthetic handles/inodes)\n", checks);
    return 0;
}