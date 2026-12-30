#pragma once
#include "jsc_mvz/v8_runtime.hpp"
#include "nxrpg/launch_manifest.hpp"

namespace nxrpg::jsc_mvz {
// Alternative implementation of the same frame contract. No V8 isolate is
// created.
class JscGameRuntime {
public:
  JscGameRuntime(const LaunchManifest &, WebRuntimeSubsystems);
  ~JscGameRuntime();
  bool initialize(bool);
  bool run_script(std::string_view, std::string_view, std::string *);
  WebRuntimeFrameResult tick_frame(const InputFrameState &, double);
  bool exit_requested() const;
  bool failed() const;
  void run_idle_slice(uint32_t) {} // JSC schedules its own GC.
  void shutdown();
  static bool accepts(const LaunchManifest &);

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
} // namespace nxrpg::jsc_mvz
