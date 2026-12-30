#include "../toolchain/horizon/HorizonThread.h"
#include <initializer_list>
#undef NDEBUG
#include <cassert>
using namespace nxrpg::horizon;
struct Mock {
    static inline int target, collector, pauses, dumps, resumes, pauseError, dumpError, resumeError;
    static inline uintptr_t sp = 0x1800;
    static inline void* active = &target;
    static void* current() { return active; }
    static int pause(void* t) { assert(t == &target); ++pauses; return pauseError; }
    static int capture(void*, Registers& r) {
        ++dumps;
        r.stackPointer = reinterpret_cast<void*>(sp);
        r.x[30] = 73;
        r.vectors[63] = 97;
        return dumpError;
    }
    static int resume(void*) { ++resumes; return resumeError; }
    [[noreturn]] static void fatal() { throw 1; }
};
int main() {
    SuspendedThread<Mock> t;
    Stack s {0x1000, 0x2000};
    t.attach();
    assert(t.suspend(s) && !Mock::pauses);
    Mock::active = &Mock::collector;
    assert(!t.suspend(s) && !t.suspend(s));
    assert(t.registers().x[30] == 73 && t.registers().vectors[63] == 97);
    t.resume();
    assert(!Mock::resumes);
    t.resume();
    assert(Mock::pauses == 1 && Mock::dumps == 1 && Mock::resumes == 1);
    Mock::pauseError = 83;
    assert(t.suspend(s) == 83 && Mock::resumes == 1);
    Mock::pauseError = 0;
    Mock::dumpError = 52;
    assert(t.suspend(s) == 52 && Mock::resumes == 2);
    Mock::dumpError = 0;
    for (uintptr_t sp : {0, 0xff0, 0x1001, 0x2000, 0x2010}) {
        Mock::sp = sp;
        assert(t.suspend(s) == -2);
    }
    assert(Mock::resumes == 7);
    t.retire();
    assert(t.suspend(s));
    bool rejected = false;
    try { t.registers(); } catch (int) { rejected = true; }
    assert(rejected);
    Mock::active = &Mock::target;
    t.attach();
    Mock::active = &Mock::collector;
    Mock::sp = 0x1800;
    assert(!t.suspend(s));
    Mock::resumeError = 16;
    try { t.resume(); } catch (int) { return 0; }
    return 1;
}
