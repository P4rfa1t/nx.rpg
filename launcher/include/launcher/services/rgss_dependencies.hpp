#pragma once
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace nxrpg::launcher {
enum class DllStatus { Unsupported, Missing, Disabled, Partial, Wrapped };
struct DllDependency {
  std::string library;
  std::string function;
  DllStatus status;
  unsigned script;
};
struct RgssDependencies {
  bool complete = false;
  unsigned scripts = 0;
  std::vector<DllDependency> calls;
  std::vector<std::string> inputs;
  std::vector<std::string> extensions;
  std::vector<std::string> fonts;
};

bool wrapped_rgss_call(std::string_view library, std::string_view function);

// Static hints, not a verdict about reachability. Reads loose scripts only.
RgssDependencies inspect_rgss(const std::filesystem::path& root, const std::string& stem,
                              unsigned version, bool win32_enabled);
}  // namespace nxrpg::launcher
