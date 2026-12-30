#ifdef NXRPG_JSC_WASM3
#include "jsc_wasm3.hpp"
#endif
#include "jsc_mvz/jsc_canvas.hpp"
#if defined(NXRPG_JSC_CANVAS)
#include "jsc_canvas_internal.hpp"
#include <atomic>
// Pinned WebKit JSHeapFinalizerPrivate.h and JSBasePrivate.h. GTK exports
// these functions without installing their private headers.
using HeapCallback = void (*)(JSContextGroupRef, void*);
extern "C" void JSContextGroupAddHeapFinalizer(JSContextGroupRef, HeapCallback, void*);
extern "C" void JSContextGroupRemoveHeapFinalizer(JSContextGroupRef, HeapCallback, void*);
extern "C" JSObjectRef JSGetMemoryUsageStatistics(JSContextRef);
#include <optional>
#if defined(NXRPG_JSC_TEST_GC)
extern "C" void JSSynchronousGarbageCollectForDebugging(JSContextRef);
#endif
#include <thread>
#endif
#include "jsc_mvz/js_engine.hpp"

#if defined(NXRPG_HAS_JAVASCRIPTCORE)
#include <JavaScriptCore/JavaScript.h>

#include <unordered_map>
#include <utility>
#include <vector>
#endif

namespace nxrpg::jsc_mvz {
#if defined(NXRPG_HAS_JAVASCRIPTCORE)
namespace {

struct ReleaseString {
  void operator()(JSStringRef s) const { JSStringRelease(s); }
};
using String = std::unique_ptr<OpaqueJSString, ReleaseString>;

String js_string(std::string_view text) {
  // The UTF-8 C API stops at NUL. Keep embedded zeros in scripts and host results.
  if (text.find('\0') == text.npos)
    return String(JSStringCreateWithUTF8CString(std::string(text).c_str()));
  std::vector<JSChar> chars;
  while (true) {
    const auto end = text.find('\0');
    String piece(JSStringCreateWithUTF8CString(std::string(text.substr(0, end)).c_str()));
    if (!piece) return {};
    if (const auto len = JSStringGetLength(piece.get())) {
      const auto* data = JSStringGetCharactersPtr(piece.get());
      chars.insert(chars.end(), data, data + len);
    }
    if (end == text.npos) break;
    chars.push_back(0);
    text.remove_prefix(end + 1);
  }
  return String(JSStringCreateWithCharacters(chars.data(), chars.size()));
}

std::string utf8(JSStringRef s) {
  if (!s) return {};
  std::string out(JSStringGetMaximumUTF8CStringSize(s), '\0');
  const auto len = JSStringGetUTF8CString(s, out.data(), out.size());
  out.resize(len ? len - 1 : 0);
  return out;
}

std::string value_text(JSContextRef ctx, JSValueRef value, JSValueRef* error) {
  String s(JSValueToStringCopy(ctx, value, error));
  return utf8(s.get());
}

JSValueRef fail(JSContextRef ctx, JSValueRef* exception, std::string_view message) {
  auto text = js_string(message);
  if (!text) text = js_string("Invalid host message");
  const JSValueRef arg = JSValueMakeString(ctx, text.get());
  if (exception) *exception = JSObjectMakeError(ctx, 1, &arg, nullptr);
  return JSValueMakeUndefined(ctx);
}

class JscEngine final : public IJscCanvasEngine {
 public:
  JscEngine() = default;
#if defined(NXRPG_JSC_CANVAS)
  explicit JscEngine(JscCanvasServices s) : services_(s) {}
  std::optional<JscCanvasServices> services_;
  std::unique_ptr<CanvasBindings> canvas_;
  std::thread::id owner_;
  std::atomic<uint64_t> collections_{0};
  static void finalized(JSContextGroupRef, void* data) {
    static_cast<JscEngine*>(data)->collections_.fetch_add(1, std::memory_order_relaxed);
  }
#endif
  ~JscEngine() override { shutdown(); }
  JsEngineKind kind() const noexcept override { return JsEngineKind::Jsc; }
  std::string_view name() const noexcept override { return "JavaScriptCore"; }

  bool initialize(const JsEngineConfig& config) override {
    if (config.kind != kind()) return false;
    if (ctx_) return true;
    JSClassDefinition global = kJSClassDefinitionEmpty;
    global.className = "NxRpgGlobal";
    JSClassRef cls = JSClassCreate(&global);
    ctx_ = JSGlobalContextCreate(cls);
    JSClassRelease(cls);
    if (!ctx_) return false;
    auto root = JSContextGetGlobalObject(ctx_);
    if (!JSObjectSetPrivate(root, this)) {
      shutdown();
      return false;
    }
    auto key = js_string("__nxrpg_call");
    auto call = JSObjectMakeFunctionWithCallback(ctx_, key.get(), &dispatch);
    JSValueRef exception = nullptr;
    JSObjectSetProperty(ctx_, root, key.get(), call,
                        kJSPropertyAttributeReadOnly | kJSPropertyAttributeDontDelete, &exception);
#ifdef NXRPG_JSC_WASM3
    if (!exception && config.enable_wasm && !nxrpg_install_wasm3(ctx_, &exception)) {
      shutdown();
      return false;
    }
#endif
    if (exception) shutdown();
#if defined(NXRPG_JSC_CANVAS)
    if (ctx_ && services_) {
      owner_ = std::this_thread::get_id();
      canvas_ = install_canvas(ctx_, *services_);
      if (!canvas_) shutdown();
      else {
        collections_ = 0;
        JSContextGroupAddHeapFinalizer(JSContextGetGroup(ctx_), finalized, this);
      }
    }
#endif
    return ctx_ != nullptr;
  }

  void shutdown() override {
    if (ctx_) {
#if defined(NXRPG_JSC_CANVAS)
      if (canvas_ && owner_ != std::this_thread::get_id()) std::terminate();
      if (canvas_) JSContextGroupRemoveHeapFinalizer(JSContextGetGroup(ctx_), finalized, this);
      canvas_.reset();
#endif
      JSObjectSetPrivate(JSContextGetGlobalObject(ctx_), nullptr);
      JSGlobalContextRelease(ctx_);
      ctx_ = nullptr;
    }
    bindings_.clear();
  }

  bool register_host_function(std::string_view name, HostFunction fn) override {
    if (!ctx_ || name.empty() || !fn) return false;
    bindings_.insert_or_assign(std::string(name), std::move(fn));
    return true;
  }

  JsEvalResult eval_script(std::string_view source, std::string_view url) override {
    if (!ctx_) return {false, {}, "JavaScriptCore not initialized"};
#if defined(NXRPG_JSC_CANVAS)
    if (canvas_ && owner_ != std::this_thread::get_id()) return {false, {}, "Wrong JSC thread"};
#endif
    if (url.empty()) url = "eval.js";
    auto script = js_string(source);
    auto origin = js_string(url);
    if (!script || !origin) return {false, {}, "Invalid UTF-8 script or URL"};
    JSValueRef error = nullptr;
    auto result = JSEvaluateScript(ctx_, script.get(), nullptr, origin.get(), 1, &error);
    std::string value;
    if (result && !error && !JSValueIsUndefined(ctx_, result)) {
      if (JSValueIsObject(ctx_, result)) {
        String json(JSValueCreateJSONString(ctx_, result, 0, &error));
        if (json) value = utf8(json.get());
      } else {
        value = value_text(ctx_, result, &error);
      }
    }
    if (error || !result) {
      std::string reason = error ? value_text(ctx_, error, nullptr) : "Evaluation failed";
      return {false, {}, std::string(url) + ": " + reason};
    }
    return {true, std::move(value), {}};
  }

  // JSC drains Promise jobs at the outermost C API return. Its public C API
  // has no budgeted idle GC or heap counters. Never force GC on a frame.
  void drain_microtasks() override {
#if defined(NXRPG_JSC_CANVAS)
    if (canvas_ && owner_ == std::this_thread::get_id()) canvas_->pump();
#endif
  }
#if defined(NXRPG_JSC_TEST_GC)
  void collect_for_test() override {
    if (canvas_ && owner_ == std::this_thread::get_id()) {
      JSSynchronousGarbageCollectForDebugging(ctx_);
      canvas_->pump();
    }
  }
#endif
  bool flush_screen() override {
#if defined(NXRPG_JSC_CANVAS)
    return canvas_ && owner_ == std::this_thread::get_id() && canvas_->flush();
#else
    return false;
#endif
  }
  void notify_idle_slice(std::uint32_t) override {}
  JsHeapMetrics heap_metrics() const noexcept override {
#if defined(NXRPG_JSC_CANVAS)
    if (canvas_ && owner_ == std::this_thread::get_id()) {
      // This enumerates live object types. Sample at window boundaries only.
      auto stats = JSGetMemoryUsageStatistics(ctx_);
      if (!stats) return {};
      auto field = [&](const char* name) -> size_t {
        String key(JSStringCreateWithUTF8CString(name));
        JSValueRef error = nullptr;
        auto v = JSObjectGetProperty(ctx_, stats, key.get(), &error);
        if (error || !v || !JSValueIsNumber(ctx_, v)) return 0;
        return static_cast<size_t>(JSValueToNumber(ctx_, v, nullptr));
      };
      return {field("heapSize"), field("extraMemorySize"), collections_.load(std::memory_order_relaxed)};
    }
#endif
    return {};
  }

 private:
  static JSValueRef dispatch(JSContextRef ctx, JSObjectRef, JSObjectRef, size_t argc,
                             const JSValueRef argv[], JSValueRef* error) {
    auto* self = static_cast<JscEngine*>(JSObjectGetPrivate(JSContextGetGlobalObject(ctx)));
    if (!self || !argc || !JSValueIsString(ctx, argv[0]))
      return fail(ctx, error, "Expected host function name as first argument");
    const auto name = value_text(ctx, argv[0], error);
    auto it = self->bindings_.find(name);
    if (it == self->bindings_.end()) return fail(ctx, error, "Unknown host function: " + name);
    const auto args = argc >= 2 && JSValueIsString(ctx, argv[1]) ? value_text(ctx, argv[1], error) : "{}";
    if (error && *error) return JSValueMakeUndefined(ctx);
    JsEvalResult result;
    try {
      result = it->second(args);
    } catch (...) {
      return fail(ctx, error, "Host callback threw an exception");
    }
    if (!result.ok) return fail(ctx, error, result.exception_utf8.empty() ? "Host call failed" : result.exception_utf8);
    auto text = js_string(result.value_utf8);
    if (!text) return fail(ctx, error, "Invalid UTF-8 host result");
    return JSValueMakeString(ctx, text.get());
  }

  JSGlobalContextRef ctx_ = nullptr;
  std::unordered_map<std::string, HostFunction> bindings_;
};
}  // namespace

std::unique_ptr<IJsEngine> create_jsc_js_engine() { return std::make_unique<JscEngine>(); }
#else
std::unique_ptr<IJsEngine> create_jsc_js_engine() { return nullptr; }
#endif
std::unique_ptr<IJscCanvasEngine> create_jsc_canvas_engine(JscCanvasServices services) {
#if defined(NXRPG_JSC_CANVAS)
  return std::make_unique<JscEngine>(services);
#else
  (void)services;
  return nullptr;
#endif
}
}  // namespace nxrpg::jsc_mvz
