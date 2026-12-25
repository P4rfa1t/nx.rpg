#pragma once
#include "nxrpg/launch_manifest.hpp"
#include <filesystem>
#include <string>
#include <vector>

namespace nxrpg::launcher {
// Order is the precedence when findings from several checks coexist.
enum class Compatibility { Clear, Limited, Unknown, Blocked };
struct Finding {
  Compatibility level;
  std::string reason;  // locale key suffix, not translated cache content
  std::string evidence;
};
struct CompatibilityReport {
  Compatibility status = Compatibility::Clear;
  std::int64_t checked = 0;
  std::vector<Finding> findings;
  std::vector<std::string> inputs;  // relative to content_root
  bool cached = false;
  void add(Compatibility, std::string reason, std::string evidence);
  void finish();
};
CompatibilityReport inspect_game(const LaunchManifest& manifest, bool needs_rtp);
CompatibilityReport check_compatibility(const LaunchManifest&, bool needs_rtp,
                                         const std::filesystem::path& sd, bool force = false);
}  // namespace nxrpg::launcher
