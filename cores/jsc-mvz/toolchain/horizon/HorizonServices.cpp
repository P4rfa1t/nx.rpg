#include "HorizonServices.h"
#include <switch.h>
namespace nxrpg::horizon {
size_t processMemory() {
    u64 size = 0;
    if (R_FAILED(svcGetInfo(&size, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0)) || !size)
        __builtin_trap();
    return size;
}
uint64_t threadNanoseconds() {
    u64 ticks = 0;
    const auto query = hosversionAtLeast(13, 0, 0) ? InfoType_ThreadTickCount : InfoType_ThreadTickCountDeprecated;
    if (R_FAILED(svcGetInfo(&ticks, query, CUR_THREAD_HANDLE, TickCountInfo_Total)))
        __builtin_trap();
    return armTicksToNs(ticks);
}
bool randomBytes(void* out, size_t size) {
    if (R_FAILED(csrngInitialize())) return false;
    const auto rc = csrngGetRandomBytes(out, size);
    csrngExit();
    return R_SUCCEEDED(rc);
}
}
