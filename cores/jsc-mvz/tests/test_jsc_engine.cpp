#include <string>

#include "jsc_mvz/js_engine.hpp"
#include "test_common.hpp"

using namespace nxrpg::jsc_mvz;

int main() {
  auto js = create_jsc_js_engine();
  if (!js || !js->initialize({.kind = JsEngineKind::Jsc})) return 1;
  NXRPG_CHECK(js->kind() == JsEngineKind::Jsc);
  auto eval = [&](std::string_view source) { return js->eval_script(source, "probe.js"); };
  NXRPG_CHECK(eval("6 * 7").value_utf8 == "42");
  NXRPG_CHECK(eval("new Intl.Collator('ja').compare('あ', 'い') < 0").value_utf8 == "true");
  NXRPG_CHECK(eval("({value:'漢字🌙'})").value_utf8 == R"({"value":"漢字🌙"})");
  NXRPG_CHECK(eval("void 0").ok);
  NXRPG_CHECK(!eval("__nxrpg_call(1)").ok);
  NXRPG_CHECK(!eval("__nxrpg_call('missing')").ok);
  NXRPG_CHECK(js->register_host_function("echo", [](std::string_view text) {
    return JsEvalResult{true, std::string(text), {}};
  }));
  NXRPG_CHECK(eval("__nxrpg_call('echo')").value_utf8 == "{}");
  NXRPG_CHECK(eval(R"(__nxrpg_call('echo','a\0b'))").value_utf8 == std::string("a\0b", 3));
  NXRPG_CHECK(js->register_host_function("echo", [](std::string_view) {
    return JsEvalResult{false, {}, "denied"};
  }));
  const auto error = eval("__nxrpg_call('echo')");
  NXRPG_CHECK(!error.ok && error.exception_utf8.find("denied") != std::string::npos);
  NXRPG_CHECK(!eval("const = 3").ok);
  NXRPG_CHECK(!eval("const cyclic={}; cyclic.self=cyclic; cyclic").ok);
  NXRPG_CHECK(eval("globalThis.out = 0; Promise.resolve(21).then(x => out = x * 2)").ok);
  js->drain_microtasks();
  NXRPG_CHECK(eval("out").value_utf8 == "42");
  const auto wasm = eval(R"js((() => {
    const bytes = new Uint8Array([0,97,115,109,1,0,0,0,1,7,1,96,2,127,127,1,127,
      3,2,1,0,7,7,1,3,97,100,100,0,0,10,9,1,7,0,32,0,32,1,106,11]);
    return new WebAssembly.Instance(new WebAssembly.Module(bytes)).exports.add(19,23);
  })())js");
  NXRPG_CHECK_MSG(wasm.ok && wasm.value_utf8 == "42", wasm.exception_utf8);
  js->shutdown();
  NXRPG_CHECK(!eval("42").ok);
  NXRPG_CHECK(js->initialize({.kind = JsEngineKind::Jsc}));
  NXRPG_CHECK(eval("typeof out").value_utf8 == "undefined");
  NXRPG_CHECK(!eval("__nxrpg_call('echo')").ok);
  return nxrpg::test::finish();
}
