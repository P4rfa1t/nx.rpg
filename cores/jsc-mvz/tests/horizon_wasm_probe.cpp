// Exercise a direct wasm3 module and the JSC API with a JS function import.
#include "horizon_bench_common.hpp"
#include "jsc_mvz/js_engine.hpp"
#include <wasm3.h>
#include <memory>

using namespace nxrpg::jsc_mvz;

static JsEvalResult runModule(std::string_view) {
  static constexpr uint8_t bytes[] = {
      0,97,115,109,1,0,0,0,1,7,1,96,2,127,127,1,127,3,2,1,0,
      7,7,1,3,97,100,100,0,0,10,9,1,7,0,32,0,32,1,106,11};
  auto fail = [](const char* reason) { return JsEvalResult{false, {}, reason}; };
  std::unique_ptr<M3Environment, decltype(&m3_FreeEnvironment)> env(
      m3_NewEnvironment(), m3_FreeEnvironment);
  if (!env) return fail("wasm3 environment");
  std::unique_ptr<M3Runtime, decltype(&m3_FreeRuntime)> runtime(
      m3_NewRuntime(env.get(), 64 * 1024, nullptr), m3_FreeRuntime);
  if (!runtime) return fail("wasm3 runtime");
  IM3Module module = nullptr;
  if (auto err = m3_ParseModule(env.get(), &module, bytes, sizeof(bytes))) return fail(err);
  if (auto err = m3_LoadModule(runtime.get(), module)) {
    m3_FreeModule(module);
    return fail(err);
  }
  IM3Function add = nullptr;
  if (auto err = m3_FindFunction(&add, runtime.get(), "add")) return fail(err);
  int32_t a = 19, b = 23, result = 0;
  const void* args[] = {&a, &b};
  const void* results[] = {&result};
  if (auto err = m3_Call(add, 2, args)) return fail(err);
  if (auto err = m3_GetResults(add, 1, results)) return fail(err);
  return {true, std::to_string(result), {}};
}

int main() {
  bench::Report report("jsc-wasm");
  report.line("LLInt + wasm3 import-free module start");
  auto js = create_jsc_js_engine();
  if (!js || !js->initialize({.kind = JsEngineKind::Jsc, .enable_baseline_jit = false,
                               .enable_wasm = true}) ||
      !js->register_host_function("wasm3", runModule)) {
    report.line("FAIL initializing JSC bridge");
    return 1;
  }
  auto value = js->eval_script("__nxrpg_call('wasm3','')", "wasm-probe.js");
  bool ok = value.ok && value.value_utf8 == "42";
  report.line(std::string(ok ? "PASS " : "FAIL ") + value.value_utf8 + value.exception_utf8);
#ifdef NXRPG_JSC_WASM3
  auto imported = js->eval_script(R"JS((()=>{
    const binary = new Uint8Array([0,97,115,109,1,0,0,0,1,6,1,96,1,127,1,127,
      2,11,1,3,101,110,118,3,105,110,99,0,0,3,2,1,0,7,7,1,3,114,117,110,0,1,
      10,8,1,6,0,32,0,16,0,11]);
    const mod = new WebAssembly.Module(binary);
    return new WebAssembly.Instance(mod,{env:{inc:x=>x+1}}).exports.run(41);
  })())JS", "wasm-import.js");
  const bool linked = imported.ok && imported.value_utf8 == "42";
  report.line(std::string(linked ? "PASS import " : "FAIL import ") + imported.value_utf8 + imported.exception_utf8);
  ok = ok && linked;
#endif
  js->shutdown();
  return !ok;
}
