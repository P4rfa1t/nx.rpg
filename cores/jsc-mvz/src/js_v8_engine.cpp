#include "jsc_mvz/js_engine.hpp"

#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>

#if defined(NXRPG_HAS_SWITCH_V8)
#include <libplatform/libplatform.h>
#include <v8-array-buffer.h>
#include <v8-context.h>
#include <v8-exception.h>
#include <v8-function.h>
#include <v8-initialization.h>
#include <v8-isolate.h>
#include <v8-json.h>
#include <v8-local-handle.h>
#include <v8-object.h>
#include <v8-persistent-handle.h>
#include <v8-platform.h>
#include <v8-primitive.h>
#include <v8-script.h>
#include <v8-statistics.h>
#include <v8-template.h>
#include <v8-version-string.h>

extern "C" {
void horizon_mman_set_code_budget(unsigned int wasm_headroom_mb, unsigned int unused_flags);
void horizon_mman_teardown(void);
}
#endif

namespace nxrpg::jsc_mvz {

#if defined(NXRPG_HAS_SWITCH_V8)
namespace {

std::string v8_to_utf8(v8::Isolate* isolate, v8::Local<v8::Value> value) {
  if (value.IsEmpty()) return {};
  v8::String::Utf8Value utf8(isolate, value);
  return *utf8 ? std::string(*utf8, static_cast<std::size_t>(utf8.length())) : std::string{};
}

v8::Local<v8::String> utf8_to_v8(v8::Isolate* isolate, std::string_view text) {
  return v8::String::NewFromUtf8(
             isolate, text.data(), v8::NewStringType::kNormal, static_cast<int>(text.size()))
      .FromMaybe(v8::String::Empty(isolate));
}

class SwitchV8JsEngine final : public IJsEngine {
 public:
  ~SwitchV8JsEngine() override { shutdown(); }

  JsEngineKind kind() const noexcept override { return JsEngineKind::SwitchV8; }
  std::string_view name() const noexcept override { return "switch-v8"; }

  bool initialize(const JsEngineConfig& config) override {
    if (initialized_) return true;
    config_ = config;

    // 32 MiB WASM headroom in Application mode (matches nx.rpg memory profile, avoids locking full RAM).
    horizon_mman_set_code_budget(config.enable_wasm ? 32u : 0u, 0u);
    v8::V8::SetFlagsFromString("--single-threaded --no-memory-pool");

    // NewSingleThreadedDefaultPlatform is required on Horizon (multi-threaded abseil/pthread faults).
    platform_ = v8::platform::NewSingleThreadedDefaultPlatform(v8::platform::IdleTaskSupport::kEnabled);
    if (!platform_) return false;

    v8::V8::InitializePlatform(platform_.get());
    v8::V8::Initialize();

    array_buffer_allocator_.reset(v8::ArrayBuffer::Allocator::NewDefaultAllocator());
    v8::Isolate::CreateParams create_params;
    create_params.array_buffer_allocator = array_buffer_allocator_.get();
    create_params.constraints.ConfigureDefaultsFromHeapSize(0, 512ULL * 1024 * 1024);

    isolate_ = v8::Isolate::New(create_params);
    if (!isolate_) {
      shutdown();
      return false;
    }
    isolate_->SetData(0, this);

    {
      v8::Isolate::Scope isolate_scope(isolate_);
      v8::HandleScope handle_scope(isolate_);

      v8::Local<v8::ObjectTemplate> global = v8::ObjectTemplate::New(isolate_);
      global->Set(
          utf8_to_v8(isolate_, "__nxrpg_call"),
          v8::FunctionTemplate::New(isolate_, &SwitchV8JsEngine::host_call_trampoline));

      v8::Local<v8::Context> ctx = v8::Context::New(isolate_, nullptr, global);
      if (ctx.IsEmpty()) {
        shutdown();
        return false;
      }
      context_.Reset(isolate_, ctx);
    }

    initialized_ = true;
    return true;
  }

  void shutdown() override {
    bindings_.clear();
    if (isolate_) {
      context_.Reset();
      isolate_->Dispose();
      isolate_ = nullptr;
    }
    if (platform_) {
      v8::V8::Dispose();
      v8::V8::DisposePlatform();
      platform_.reset();
    }
    array_buffer_allocator_.reset();
    if (initialized_) {
      horizon_mman_teardown();
    }
    initialized_ = false;
  }

  bool register_host_function(std::string_view name, HostFunction fn) override {
    if (!initialized_ || name.empty() || !fn) return false;
    bindings_[std::string(name)] = std::move(fn);
    return true;
  }

  JsEvalResult eval_script(std::string_view source_utf8, std::string_view source_url) override {
    if (!initialized_ || !isolate_) {
      return {false, "", "switch-v8 not initialized"};
    }

    v8::Isolate::Scope isolate_scope(isolate_);
    v8::HandleScope handle_scope(isolate_);
    v8::Local<v8::Context> ctx = context_.Get(isolate_);
    v8::Context::Scope context_scope(ctx);
    v8::TryCatch try_catch(isolate_);

    v8::ScriptOrigin origin(utf8_to_v8(isolate_, source_url.empty() ? "eval.js" : source_url));
    v8::Local<v8::String> src = utf8_to_v8(isolate_, source_utf8);

    v8::Local<v8::Script> script;
    if (!v8::Script::Compile(ctx, src, &origin).ToLocal(&script)) {
      return {false, "", format_exception(ctx, try_catch)};
    }

    v8::Local<v8::Value> result;
    if (!script->Run(ctx).ToLocal(&result)) {
      return {false, "", format_exception(ctx, try_catch)};
    }

    isolate_->PerformMicrotaskCheckpoint();
    if (try_catch.HasCaught()) {
      return {false, "", format_exception(ctx, try_catch)};
    }

    if (result->IsUndefined()) {
      return {true, "", ""};
    }
    if (result->IsObject() && !result->IsString()) {
      v8::Local<v8::String> json_str;
      if (v8::JSON::Stringify(ctx, result).ToLocal(&json_str)) {
        return {true, v8_to_utf8(isolate_, json_str), ""};
      }
    }
    return {true, v8_to_utf8(isolate_, result), ""};
  }

  void drain_microtasks() override {
    if (!initialized_ || !isolate_) return;
    v8::Isolate::Scope isolate_scope(isolate_);
    v8::HandleScope handle_scope(isolate_);
    v8::Local<v8::Context> ctx = context_.Get(isolate_);
    v8::Context::Scope context_scope(ctx);
    if (platform_) {
      while (v8::platform::PumpMessageLoop(platform_.get(), isolate_)) {
      }
    }
    isolate_->PerformMicrotaskCheckpoint();
  }

  void notify_idle_slice(std::uint32_t budget_us) override {
    if (!initialized_ || !isolate_ || !platform_ || budget_us == 0) return;
    v8::Isolate::Scope isolate_scope(isolate_);
    v8::platform::RunIdleTasks(platform_.get(), isolate_, static_cast<double>(budget_us) * 1e-6);
    ++idle_slices_;
  }

  JsHeapMetrics heap_metrics() const noexcept override {
    JsHeapMetrics out{};
    if (!initialized_ || !isolate_) return out;
    v8::HeapStatistics hs;
    isolate_->GetHeapStatistics(&hs);
    out.heap_bytes = hs.used_heap_size();
    out.external_bytes = hs.external_memory();
    out.gc_runs = idle_slices_;
    return out;
  }

 private:
  static void host_call_trampoline(const v8::FunctionCallbackInfo<v8::Value>& info) {
    v8::Isolate* isolate = info.GetIsolate();
    auto* self = static_cast<SwitchV8JsEngine*>(isolate->GetData(0));
    if (!self || info.Length() < 1 || !info[0]->IsString()) {
      isolate->ThrowError("Expected host function name as first argument");
      return;
    }

    const std::string fn_name = v8_to_utf8(isolate, info[0]);
    const std::string args_json = (info.Length() >= 2 && info[1]->IsString())
                                      ? v8_to_utf8(isolate, info[1])
                                      : std::string("{}");

    auto it = self->bindings_.find(fn_name);
    if (it == self->bindings_.end()) {
      const std::string msg = "Unknown host function: " + fn_name;
      isolate->ThrowError(utf8_to_v8(isolate, msg));
      return;
    }

    const JsEvalResult res = it->second(args_json);
    if (!res.ok) {
      isolate->ThrowError(utf8_to_v8(isolate, res.exception_utf8.empty() ? "Host call failed" : res.exception_utf8));
      return;
    }
    info.GetReturnValue().Set(utf8_to_v8(isolate, res.value_utf8));
  }

  std::string format_exception(v8::Local<v8::Context> ctx, const v8::TryCatch& tc) {
    std::string msg = v8_to_utf8(isolate_, tc.Exception());
    v8::Local<v8::Message> m = tc.Message();
    if (!m.IsEmpty()) {
      const std::string file = v8_to_utf8(isolate_, m->GetScriptOrigin().ResourceName());
      const int line = m->GetLineNumber(ctx).FromMaybe(-1);
      if (!file.empty() && line >= 0) {
        msg = file + ":" + std::to_string(line) + ": " + msg;
      }
    }
    return msg;
  }

  bool initialized_ = false;
  JsEngineConfig config_{};
  std::unique_ptr<v8::Platform> platform_;
  std::unique_ptr<v8::ArrayBuffer::Allocator> array_buffer_allocator_;
  v8::Isolate* isolate_ = nullptr;
  v8::Global<v8::Context> context_;
  std::unordered_map<std::string, HostFunction> bindings_;
  std::uint64_t idle_slices_ = 0;
};

}  // namespace

std::unique_ptr<IJsEngine> create_v8_js_engine() {
  return std::make_unique<SwitchV8JsEngine>();
}
#else
std::unique_ptr<IJsEngine> create_v8_js_engine() {
  return nullptr;
}
#endif

}  // namespace nxrpg::jsc_mvz
