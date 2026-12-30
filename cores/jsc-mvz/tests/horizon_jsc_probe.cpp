// Standalone LLInt bring-up. Deliberately ignores launch.json and game data.
#include <switch.h>
#include <cstdio>
#include "jsc_mvz/js_engine.hpp"

using namespace nxrpg::jsc_mvz;

static bool runProbe() {
    auto js = create_jsc_js_engine();
    if (!js || !js->initialize({.kind = JsEngineKind::Jsc, .enable_baseline_jit = false, .enable_wasm = false}))
        return false;
    if (!js->register_host_function("echo", [](std::string_view s) {
        return JsEvalResult{true, std::string(s), {}};
    })) return false;
    auto check = [&](const char* label, const char* src) {
        auto result = js->eval_script(src, "horizon-probe.js");
        const bool ok = result.ok && result.value_utf8 == "true";
        std::printf("%s: %s %.180s\n", label, ok ? "PASS" : "FAIL", result.exception_utf8.c_str());
        consoleUpdate(nullptr);
        return ok;
    };
    bool ok = check("LLInt / native call", "__nxrpg_call('echo','漢字🌙') === '漢字🌙'");
    ok &= check("ICU", "new Intl.Collator('ja').compare('あ','い') < 0 && new Intl.NumberFormat('en-US').format(1234) === '1,234'");
    ok &= check("Promise setup", "globalThis.answer = 0; Promise.resolve(42).then(v => answer = v); true");
    js->drain_microtasks();
    ok &= check("Promise result", "answer === 42");
    ok &= check("allocation stress", R"js((() => {
        const keep = [];
        for (let i = 0; i < 200; ++i) {
            const a = Array.from({length: 5000}, (_, j) => ({i, j}));
            keep.push(a[4999]);
        }
        return keep.every((v, i) => v.i === i && v.j === 4999);
    })())js");
    js->shutdown();
    return ok;
}

int main() {
    consoleInit(nullptr);
    std::puts("JavaScriptCore interpreter probe");
    consoleUpdate(nullptr);
    const bool ok = runProbe();
    std::printf("%s. Press + to exit.\n", ok ? "PASS" : "FAIL");
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        consoleUpdate(nullptr);
    }
    consoleExit(nullptr);
    return !ok;
}
