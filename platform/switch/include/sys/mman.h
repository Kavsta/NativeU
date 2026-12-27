// nxm1: <sys/mman.h> for Horizon (newlib has none). Anonymous private mappings only, no files, no W+X.
//  * small/ordinary maps come from the libnx heap (page-aligned, zero-filled);
//  * MAP_NORESERVE maps of >= 1 GiB are the guest window (memory.cpp's 4 GiB + 1 MiB arena): a reserved
//    virtual range whose 2 MiB granules are committed on first touch (nx_platform.cpp), or MAP_FAILED when
//    the host cannot commit lazily, so memory.cpp falls back to its page-table (legacy) store.
#pragma once
#include <stddef.h>
#include <sys/types.h>

#define PROT_NONE 0x0
#define PROT_READ 0x1
#define PROT_WRITE 0x2
#define PROT_EXEC 0x4
#define MAP_SHARED 0x01
#define MAP_PRIVATE 0x02
#define MAP_FIXED 0x10
#define MAP_ANON 0x1000
#define MAP_ANONYMOUS MAP_ANON
#define MAP_NORESERVE 0x40
#define MAP_FAILED ((void*)-1)
#define MADV_DONTNEED 4
#define MADV_FREE 5

#ifdef __cplusplus
extern "C" {
#endif
void* mmap(void* addr, size_t length, int prot, int flags, int fd, off_t offset);
int munmap(void* addr, size_t length);
int madvise(void* addr, size_t length, int advice);
int mprotect(void* addr, size_t length, int prot);
#ifdef __cplusplus
}
#endif
