// LLInt only. Back virtual reservations with aligned newlib pages. libnx can
// change heap permissions but cannot make a malloc allocation executable.
#include "config.h"
#include <wtf/OSAllocator.h>
#include <wtf/PageBlock.h>
extern "C" {
#include <switch/kernel/svc.h>
}
#include <malloc.h>
#include <cstring>

namespace WTF {

bool OSAllocator::tryProtect(void* ptr, size_t size, bool read, bool write)
{
    if (!size) return true;
    if (!ptr || !isPageAligned(ptr) || !isPageAligned(size) || (write && !read)) return false;
    return !svcSetMemoryPermission(ptr, size, write ? Perm_Rw : read ? Perm_R : Perm_None);
}

void OSAllocator::protect(void* ptr, size_t size, bool read, bool write)
{
    RELEASE_ASSERT(tryProtect(ptr, size, read, write));
}

void* OSAllocator::tryReserveUncommittedAligned(size_t bytes, size_t alignment, Usage usage,
    void*, bool writable, bool executable, bool jitCage, unsigned guards)
{
    // StructureMemoryManager halves its requested 4 GiB range on failure.
    if (usage == StructureAllocatorPages && bytes > 64 * 1024 * 1024) return nullptr;
    if (!bytes || !isPageAligned(bytes) || executable || jitCage || alignment < pageSize() ||
        (alignment & (alignment - 1)) || (guards && alignment > pageSize())) return nullptr;
    const size_t pad = size_t(guards) * pageSize();
    if (pad > (SIZE_MAX - bytes) / 2) return nullptr;
    const size_t total = bytes + pad * 2;
    auto* base = static_cast<unsigned char*>(memalign(alignment, total));
    if (!base) return nullptr;
    auto* data = base + pad;
    std::memset(data, 0, bytes);
    if ((pad && (!tryProtect(base, pad, false, false) || !tryProtect(data + bytes, pad, false, false))) ||
        (!writable && !tryProtect(data, bytes, true, false))) {
        protect(base, total, true, true);
        free(base);
        return nullptr;
    }
    return data;
}

void* OSAllocator::tryReserveUncommitted(size_t n, Usage usage, void* addr, bool w, bool x, bool cage, unsigned guards)
{
    return tryReserveUncommittedAligned(n, pageSize(), usage, addr, w, x, cage, guards);
}
void* OSAllocator::tryReserveAndCommit(size_t n, Usage usage, void* addr, bool w, bool x, bool cage, unsigned guards)
{
    return tryReserveUncommitted(n, usage, addr, w, x, cage, guards);
}
void* OSAllocator::reserveUncommitted(size_t n, Usage usage, void* addr, bool w, bool x, bool cage, unsigned guards)
{
    auto* data = tryReserveUncommitted(n, usage, addr, w, x, cage, guards);
    RELEASE_ASSERT(data);
    return data;
}
void* OSAllocator::reserveAndCommit(size_t n, Usage usage, void* addr, bool w, bool x, bool cage, unsigned guards)
{
    return reserveUncommitted(n, usage, addr, w, x, cage, guards);
}
void OSAllocator::commit(void* data, size_t size, bool writable, bool executable)
{
    RELEASE_ASSERT(!executable);
    protect(data, size, true, writable);
}
void OSAllocator::decommit(void* data, size_t size)
{
    if (!size) return;
    protect(data, size, true, true);
    std::memset(data, 0, size);
    protect(data, size, false, false);
}
void OSAllocator::releaseDecommitted(void* data, size_t size, unsigned guards)
{
    if (!data) return;
    const size_t pad = size_t(guards) * pageSize();
    auto* base = static_cast<unsigned char*>(data) - pad;
    protect(base, size + 2 * pad, true, true);
    free(base);
}
void OSAllocator::hintMemoryNotNeededSoon(void*, size_t) { }
} // namespace WTF
