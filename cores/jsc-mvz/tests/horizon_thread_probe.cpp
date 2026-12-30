// Standalone hardware test. No game, save, launcher or filesystem access.
#include <switch.h>
#include <atomic>
#include <cstdio>
#include "../toolchain/horizon/HorizonThread.h"

using namespace nxrpg::horizon;
namespace {
SuspendedThread<> target;
Stack bounds;
std::atomic<bool> ready, stop;
std::atomic<unsigned> ticks;
void worker(void*) {
    target.attach();
    bounds = Kernel::currentStack();
    ready.store(true, std::memory_order_release);
    while (!stop.load(std::memory_order_acquire)) ticks.fetch_add(1, std::memory_order_relaxed);
    target.retire();
}
int check() {
    if (!Kernel::currentStack().low) return -1;
    Thread thread {};
    if (auto rc = threadCreate(&thread, worker, nullptr, nullptr, 128 * 1024, 0x2c, -2)) return rc;
    if (auto rc = threadStart(&thread)) {
        threadClose(&thread);
        return rc;
    }
    for (int i = 0; i < 2000 && !ready.load(std::memory_order_acquire); ++i) svcSleepThread(1000000);
    int rc = -2;
    if (ready.load(std::memory_order_acquire) && bounds.low) {
        rc = target.suspend(bounds);
        if (!rc) {
            auto before = ticks.load();
            const auto& regs = target.registers();
            if (!regs.pc || !bounds.contains(reinterpret_cast<uintptr_t>(regs.stackPointer))) rc = -3;
            if (ticks.load() != before) rc = -4;
            target.resume();
            for (int i = 0; i < 2000 && ticks.load() == before; ++i) svcSleepThread(1000000);
            if (ticks.load() == before) rc = -5;
        }
    }
    stop.store(true, std::memory_order_release);
    if (R_FAILED(threadWaitForExit(&thread))) Kernel::fatal();
    if (R_FAILED(threadClose(&thread))) return -6;
    return rc;
}
}
int main() {
    consoleInit(nullptr);
    int result = check();
    std::printf("Horizon thread probe: %s (0x%x)\nPress + to exit.\n", result ? "FAIL" : "PASS", unsigned(result));
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        consoleUpdate(nullptr);
    }
    consoleExit(nullptr);
    return result != 0;
}
