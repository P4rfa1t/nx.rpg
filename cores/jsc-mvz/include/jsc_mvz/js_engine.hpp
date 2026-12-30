#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace nxrpg::jsc_mvz {

enum class JsEngineKind : std::uint8_t {
  StubHost = 0,
  Jsc,       // JavaScriptCore (LLInt + Baseline -> DFG, native WASM, full ICU)
  SwitchV8,  // Optional Stage 1 transition sharing the same C++ host interface
};

struct JsEngineConfig {
  JsEngineKind kind = JsEngineKind::Jsc;
  bool enable_baseline_jit = true;
  bool enable_dfg_jit = false;  // Deferred to Stage 2 benchmark decision
  bool enable_ftl_jit = false;  // Disabled on Switch 1 to save code memory
  bool enable_wasm = true;
  std::uint32_t startup_script_timeout_ms = 30000;
};

struct JsEvalResult {
  bool ok = false;
  std::string value_utf8;
  std::string exception_utf8;
};

struct JsHeapMetrics {
  std::size_t heap_bytes = 0;
  std::size_t external_bytes = 0;
  std::uint64_t gc_runs = 0;
};

using HostFunction = std::function<JsEvalResult(std::string_view args_json)>;

/// Thin JS engine binding decoupled from Horizon C++ subsystems.
/// Upper layer (`cores/nxjs-mvz/shim/`) interacts exclusively through registered host bindings.
class IJsEngine {
 public:
  virtual ~IJsEngine() = default;

  [[nodiscard]] virtual JsEngineKind kind() const noexcept = 0;
  [[nodiscard]] virtual std::string_view name() const noexcept = 0;

  virtual bool initialize(const JsEngineConfig& config) = 0;
  virtual void shutdown() = 0;

  virtual bool register_host_function(std::string_view name, HostFunction fn) = 0;
  [[nodiscard]] virtual JsEvalResult eval_script(
      std::string_view source_utf8,
      std::string_view source_url) = 0;

  /// Drains pending microtasks / Promise jobs on Core 0 main thread.
  virtual void drain_microtasks() = 0;

  /// Cooperative idle hint (e.g., incremental GC slice when frame budget allows).
  virtual void notify_idle_slice(std::uint32_t budget_us) = 0;

  [[nodiscard]] virtual JsHeapMetrics heap_metrics() const noexcept = 0;
};

[[nodiscard]] std::unique_ptr<IJsEngine> create_stub_js_engine();

/// Optional JavaScriptCore C API backend. Returns nullptr when excluded at build time.
[[nodiscard]] std::unique_ptr<IJsEngine> create_jsc_js_engine();

/// Creates the Stage 1 transition switch-v8 engine implementing the same IJsEngine contract
/// (returns nullptr on builds without switch-v8).
[[nodiscard]] std::unique_ptr<IJsEngine> create_v8_js_engine();

}  // namespace nxrpg::jsc_mvz
