#pragma once

#include <cstdint>
#include <limits>

namespace nxrpg::horizon {

// WTF serializes suspend/resume and retirement with ThreadSuspendLocker. Never
// allocate, log, or acquire another mutex while a mutator might be paused.
struct Stack {
    uintptr_t low { 0 };
    uintptr_t high { 0 };
    bool contains(uintptr_t sp) const {
        return low && !(low & 7) && !(high & 7) && sp >= low && sp < high && !(sp & 15);
    }
};

struct Registers {
    void* stackPointer { nullptr };
    uint64_t x[31] {};
    uint64_t pc { 0 };
    uint64_t vectors[64] {};
};

struct Kernel {
    static void* current();
    static Stack currentStack();
    static int pause(void*);
    static int resume(void*);
    static int capture(void*, Registers&);
    [[noreturn]] static void fatal();
};

template<class Api = Kernel> class SuspendedThread {
public:
    void attach() { thread = Api::current(); }
    void retire() {
        if (depth) Api::fatal();
        thread = nullptr;
    }
    int suspend(Stack stack) {
        void* self = Api::current();
        if (!self || !thread || self == thread || depth == std::numeric_limits<unsigned>::max())
            return -1;
        if (depth) {
            ++depth;
            return 0;
        }
        if (int rc = Api::pause(thread)) return rc;
        saved = {};
        int rc = Api::capture(thread, saved);
        if (rc || !stack.contains(reinterpret_cast<uintptr_t>(saved.stackPointer))) {
            if (Api::resume(thread)) Api::fatal();
            return rc ? rc : -2;
        }
        depth = 1;
        return 0;
    }
    void resume() {
        if (!depth) Api::fatal();
        if (!--depth && Api::resume(thread)) Api::fatal();
    }
    const Registers& registers() const {
        if (!depth) Api::fatal();
        return saved;
    }
private:
    void* thread { nullptr };
    unsigned depth { 0 };
    Registers saved;
};

} // namespace nxrpg::horizon
