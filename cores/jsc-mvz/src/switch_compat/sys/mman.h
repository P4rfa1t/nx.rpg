#pragma once
/* Switch-only private shim for upstream rpmalloc.c (which includes <sys/mman.h> unconditionally
 * under !defined(_WIN32)). GeneralHeap always provides custom memory_map/memory_unmap callbacks,
 * so these POSIX fallback stubs are never invoked at runtime. */
#include <stddef.h>
#include <sys/types.h>
#include <unistd.h>

#define PROT_NONE  0x0
#define PROT_READ  0x1
#define PROT_WRITE 0x2
#define MAP_PRIVATE   0x02
#define MAP_ANONYMOUS 0x20
#define MAP_FAILED ((void*)-1)
#define POSIX_MADV_DONTNEED 4

#ifndef _SC_PAGESIZE
#define _SC_PAGESIZE 30
#endif

static inline long nxrpg_switch_sysconf(int name) {
  return (name == _SC_PAGESIZE) ? 4096L : -1L;
}
#define sysconf nxrpg_switch_sysconf

static inline int posix_madvise(void* addr, size_t len, int advice) {
  (void)addr;
  (void)len;
  (void)advice;
  return 0;
}

static inline void* mmap(void* addr, size_t len, int prot, int flags, int fd, off_t offset) {
  (void)addr;
  (void)len;
  (void)prot;
  (void)flags;
  (void)fd;
  (void)offset;
  return MAP_FAILED;
}

static inline int munmap(void* addr, size_t len) {
  (void)addr;
  (void)len;
  return -1;
}
