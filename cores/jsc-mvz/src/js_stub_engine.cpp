#include "jsc_mvz/js_engine.hpp"

#include <unordered_map>

namespace nxrpg::jsc_mvz {

namespace {

class StubHostJsEngine final : public IJsEngine {
 public:
  JsEngineKind kind() const noexcept override { return JsEngineKind::StubHost; }
  std::string_view name() const noexcept override { return "stub-host"; }

  bool initialize(const JsEngineConfig& config) override {
    config_ = config;
    initialized_ = true;
    return true;
  }

  void shutdown() override {
    bindings_.clear();
    initialized_ = false;
  }

  bool register_host_function(std::string_view name, HostFunction fn) override {
    if (!initialized_ || name.empty() || !fn) return false;
    bindings_[std::string(name)] = std::move(fn);
    return true;
  }

  JsEvalResult eval_script(std::string_view source_utf8, std::string_view /*source_url*/) override {
    if (!initialized_) {
      return {false, "", "JS engine not initialized"};
    }
    // Minimal dispatch for host-binding smoke checks: "call:<name>:<args>"
    constexpr std::string_view kPrefix = "call:";
    if (source_utf8.starts_with(kPrefix)) {
      const auto rest = source_utf8.substr(kPrefix.size());
      const auto sep = rest.find(':');
      const auto fn_name = (sep == std::string_view::npos) ? rest : rest.substr(0, sep);
      const auto args = (sep == std::string_view::npos) ? std::string_view{} : rest.substr(sep + 1);
      auto it = bindings_.find(std::string(fn_name));
      if (it == bindings_.end()) {
        return {false, "", "Host function not found: " + std::string(fn_name)};
      }
      return it->second(args);
    }
    return {true, std::string(source_utf8), ""};
  }

  void drain_microtasks() override {}

  void notify_idle_slice(std::uint32_t /*budget_us*/) override {
    ++metrics_.gc_runs;
  }

  JsHeapMetrics heap_metrics() const noexcept override { return metrics_; }

 private:
  bool initialized_ = false;
  JsEngineConfig config_{};
  JsHeapMetrics metrics_{};
  std::unordered_map<std::string, HostFunction> bindings_;
};

}  // namespace

std::unique_ptr<IJsEngine> create_stub_js_engine() {
  return std::make_unique<StubHostJsEngine>();
}

}  // namespace nxrpg::jsc_mvz
