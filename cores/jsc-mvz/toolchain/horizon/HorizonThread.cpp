#include "HorizonThread.h"

#include <switch.h>
#include <cstring>

namespace nxrpg::horizon {

void* Kernel::current() { return threadGetSelf(); }
int Kernel::pause(void* thread) { return threadPause(static_cast<::Thread*>(thread)); }
int Kernel::resume(void* thread) { return threadResume(static_cast<::Thread*>(thread)); }
[[noreturn]] void Kernel::fatal() { __builtin_trap(); }

Stack Kernel::currentStack() {
    const auto* self = threadGetSelf();
    if (!self) return {};
    // stack_mem may be null (main) or unmapped (worker). The active stack
    // lives in stack_mirror. Exclude the thread's TLS and reentrancy area.
    const auto low = reinterpret_cast<uintptr_t>(self->stack_mirror);
    if (!low || self->stack_sz > UINTPTR_MAX - low) return {};
    Stack stack {low, low + self->stack_sz};
    uintptr_t sp;
    asm volatile("mov %0, sp" : "=r"(sp));
    if (!stack.contains(sp)) return {};
    MemoryInfo region {};
    u32 page {};
    if (R_FAILED(svcQueryMemory(&region, &page, sp)) || !(region.perm & Perm_R) ||
        low < region.addr || stack.high - region.addr > region.size) return {};
    return stack;
}

int Kernel::capture(void* thread, Registers& out) {
    // Horizon may omit x0-x18 in an SVC. Clear those slots rather than
    // scanning stale data. Never rely on TPIDR_EL0 (unavailable before 6.0).
    ThreadContext ctx {};
    if (auto rc = threadDumpContext(&ctx, static_cast<::Thread*>(thread))) return rc;
    if (!threadContextIsAArch64(&ctx)) return -3;
    out.stackPointer = reinterpret_cast<void*>(ctx.sp);
    for (unsigned i = 0; i < 29; ++i) out.x[i] = ctx.cpu_gprs[i].x;
    out.x[29] = ctx.fp;
    out.x[30] = ctx.lr;
    out.pc = ctx.pc.x;
    static_assert(sizeof(out.vectors) == sizeof(ctx.fpu_gprs));
    std::memcpy(out.vectors, ctx.fpu_gprs, sizeof(ctx.fpu_gprs));
    return 0;
}

} // namespace nxrpg::horizon
