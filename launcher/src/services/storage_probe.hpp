#pragma once

#include <filesystem>
#include "launcher/services/zip_install_service.hpp"

namespace nxrpg::launcher {
namespace storage_diagnostics {
constexpr unsigned module(unsigned rc) { return rc & 0x1ffu; }
constexpr unsigned description(unsigned rc) { return (rc >> 9) & 0x1fffu; }
static_assert(module(0x202) == 2 && description(0x202) == 1);
static_assert(module(0x2ee602) == 2 && description(0x2ee602) == 6003);
}  // namespace storage_diagnostics
std::string probe_install_names(const std::filesystem::path& sandbox, const std::string& sample);
ZipInstallService::StorageReport probe_storage(const std::filesystem::path& root, bool skip_unicode);
bool prior_name_failure(const std::filesystem::path& root);
}
