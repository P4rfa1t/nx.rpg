#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

#include "launcher/services/i18n_service.hpp"
#include "launcher/services/zip_install_service.hpp"

namespace nxrpg::launcher::views {

inline std::string format_bytes(std::uint64_t bytes) {
  char buffer[48];
  constexpr double kib = 1024.0;
  constexpr double mib = kib * 1024.0;
  constexpr double gib = mib * 1024.0;
  const double size = static_cast<double>(bytes);
  if (size >= gib) std::snprintf(buffer, sizeof buffer, "%.1f GB", size / gib);
  else if (size >= mib) std::snprintf(buffer, sizeof buffer, "%.1f MB", size / mib);
  else if (size >= kib) std::snprintf(buffer, sizeof buffer, "%.0f KB", size / kib);
  else std::snprintf(buffer, sizeof buffer, "%llu B", static_cast<unsigned long long>(bytes));
  return buffer;
}

inline std::string describe_archive_state(const I18nService& i18n, const ZipInstallService::Archive& archive) {
  if (archive.installed) return i18n.translate("zip.installed_badge", "Installed");
  if (!archive.retry_token.empty()) return i18n.translate("zip.retry_badge", "Recoverable");
  if (archive.existing_game) return i18n.translate("zip.game_badge", "Game exists");
  if (!archive.separate_folder.empty()) return i18n.translate("zip.separate_badge", "Install copy");
  if (archive.incomplete) return i18n.translate("zip.interrupted_badge", "Incomplete");
  if (archive.name_conflict) return i18n.translate("zip.conflict_badge", "Name conflict");
  return i18n.translate("zip.pending_badge", "Pending");
}

inline std::string describe_zip_cleanup(const I18nService& i18n, bool removed) {
  return removed ? i18n.translate("zip.removed", "Source archive deleted.")
                 : i18n.translate("zip.not_removed", "Source archive kept.");
}

inline std::string describe_zip_result(const I18nService& i18n, ZipInstallService::Result result) {
  using Result = ZipInstallService::Result;
  switch (result) {
    case Result::Idle: return {};
    case Result::Installing: return i18n.translate("zip.installing", "Extracting");
    case Result::Installed: return i18n.translate("zip.install_done", "Installation complete.");
    case Result::Cancelled: return i18n.translate("zip.cancelled", "Installation cancelled.");
    case Result::InvalidZip: return i18n.translate("zip.invalid", "Invalid or unsupported archive. Use a single, unencrypted ZIP, RAR or 7Z file.");
    case Result::UnsafeEntry: return i18n.translate("zip.unsafe", "The archive contains an unsafe or duplicate path.");
    case Result::UnsupportedGame: return i18n.translate("zip.no_game", "No supported RPG Maker game found in the archive.");
    case Result::NoSpace: return i18n.translate("zip.no_space", "Insufficient SD card space.");
    case Result::DestinationExists: return i18n.translate("zip.duplicate", "This game name is already in use. Rename the archive to install separately.");
    case Result::IncompatiblePath: return i18n.translate("zip.incompatible_path", "SD path check failed. Cannot map this archive layout.");
    case Result::IoError: return i18n.translate("zip.io_error", "Could not read the archive or write to the SD card.");
  }
  return {};
}

}  // namespace nxrpg::launcher::views
