#include "launcher/services/library_service.hpp"
#include "launcher/services/zip_install_service.hpp"
#include "nxrpg/json.hpp"
#include "test_common.hpp"

#include <archive.h>
#include <archive_entry.h>
#include <minizip/zip.h>

#include <clocale>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <initializer_list>
#include <iterator>
#include <thread>
#include <utility>

namespace fs = std::filesystem;
using nxrpg::launcher::ZipInstallService;
using Result = ZipInstallService::Result;
using namespace std::chrono_literals;

#ifdef NXRPG_TEST_FILE_FAILURES
namespace {
std::atomic<bool> block_archive_removal{false};
std::atomic<int> fail_sync_at{0};
}

extern "C" int __real_fsync(int fd);
extern "C" int __wrap_fsync(int fd) {
  if (fail_sync_at.load() && fail_sync_at.fetch_sub(1) == 1) {
    errno = EIO;
    return -1;
  }
  return __real_fsync(fd);
}

extern "C" int __real_unlink(const char* path);
extern "C" int __wrap_unlink(const char* path) {
  if (block_archive_removal.load() && std::string_view(path).ends_with(".zip")) {
    errno = EACCES;
    return -1;
  }
  return __real_unlink(path);
}
#endif

namespace {

void write_zip(const fs::path& path,
               std::initializer_list<std::pair<const char*, std::string_view>> files,
               int method = Z_DEFLATED) {
  zipFile zip = zipOpen64(path.string().c_str(), APPEND_STATUS_CREATE);
  NXRPG_CHECK(zip != nullptr);
  if (!zip) return;
  for (const auto& [name, contents] : files) {
    NXRPG_CHECK(zipOpenNewFileInZip64(zip, name, nullptr, nullptr, 0, nullptr, 0,
        nullptr, method, method == Z_DEFLATED ? Z_BEST_SPEED : 0, 0) == ZIP_OK);
    NXRPG_CHECK(zipWriteInFileInZip(zip, contents.data(), static_cast<unsigned>(contents.size())) == ZIP_OK);
    NXRPG_CHECK(zipCloseFileInZip(zip) == ZIP_OK);
  }
  NXRPG_CHECK(zipClose(zip, nullptr) == ZIP_OK);
}

// Synthetic, stored RAR4 and RAR5 archives containing only www/js/rpg_core.js ("// MV").
// libarchive does not provide a RAR writer.
using namespace std::string_view_literals;
constexpr auto rar4 = "Rar!\x1a\x07\x00\xcf\x90\x73\x00\x00\x0d\x00\x00\x00\x00\x00\x00\x00"
                      "\x78\x18\x74\x00\x80\x32\x00\x05\x00\x00\x00\x05\x00\x00\x00\x02"
                      "\xc9\x73\x70\x82\x00\x00\x21\x50\x14\x30\x12\x00\x20\x00\x00\x00"
                      "www/js/rpg_core.js// MV\xc4\x3d\x7b\x00\x40\x07\x00"sv;
constexpr auto rar5 = "Rar!\x1a\x07\x01\x00\xc5\x1a\x33\x32\x03\x01\x00\x00"
                      "\xf5\xb7\x8f\x05\x1f\x02\x02\x05\x04\x05\x20\xc9\x73\x70\x82\x00\x00\x12"
                      "www/js/rpg_core.js// MV\x19\xb2\x3a\x35\x03\x05\x00\x00"sv;

void write_7z(const fs::path& path, std::initializer_list<std::pair<const char*, std::string_view>> files) {
  auto* writer = archive_write_new();
  NXRPG_CHECK(archive_write_set_format_7zip(writer) == ARCHIVE_OK);
  NXRPG_CHECK(archive_write_open_filename(writer, path.string().c_str()) == ARCHIVE_OK);
  for (const auto& [name, contents] : files) {
    auto* entry = archive_entry_new();
    archive_entry_set_pathname_utf8(entry, name);
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_perm(entry, 0644);
    archive_entry_set_size(entry, contents.size());
    NXRPG_CHECK(archive_write_header(writer, entry) == ARCHIVE_OK);
    NXRPG_CHECK(archive_write_data(writer, contents.data(), contents.size()) == static_cast<la_ssize_t>(contents.size()));
    archive_entry_free(entry);
  }
  NXRPG_CHECK(archive_write_close(writer) == ARCHIVE_OK);
  NXRPG_CHECK(archive_write_free(writer) == ARCHIVE_OK);
}

Result finish(ZipInstallService& installer) {
  const auto deadline = std::chrono::steady_clock::now() + 10s;
  auto status = installer.status();
  while (status.result == Result::Installing && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(1ms);
    status = installer.status();
  }
  return status.result;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc == 3 && std::string_view(argv[1]) == "--pending") {
    for (const auto& name : ZipInstallService(argv[2]).pending()) std::cout << name << '\n';
    return 0;
  }
  nxrpg::test::TempDir fixture("zip_install");
  const auto root = fixture.path();
  const auto games = root / "games";
  fs::create_directory(games);
  ZipInstallService installer(root);

  auto install = [&](const std::string& name) {
    NXRPG_CHECK(installer.start(name));
    const auto result = finish(installer);
    const auto status = installer.status();
    if (result != Result::Installed) NXRPG_CHECK(!status.source_removed);
    NXRPG_CHECK(fs::is_regular_file(games / name) != status.source_removed);
    for (const auto& entry : fs::directory_iterator(games)) {
      NXRPG_CHECK(!entry.path().filename().string().starts_with(".nxrpg-install-"));
    }
    return result;
  };

  if (argc > 1) {
    // Run with a temporary filesystem smaller than the extracted fixture.
    const std::string large(32 * 1024 * 1024, 'x');
    write_zip(games / "NoSpace.zip", {{"large.bin", large}});
    NXRPG_CHECK(install("NoSpace.zip") == Result::NoSpace);
    NXRPG_CHECK(!fs::exists(games / "NoSpace"));
    return nxrpg::test::finish();
  }

#ifndef _WIN32
  {
    write_zip(games / "().zip", {{"テスト(内层)/", ""}, {"テスト(内层)/Game.ini", "[Game]"}});
    const auto listed = installer.archives();
    NXRPG_CHECK(listed.size() == 1 && listed.front().name == "().zip" &&
                listed.front().folder_hint == "テスト(内层)");
    fs::remove(games / "().zip");
    nxrpg::test::TempDir unicode("zip_install_unicode");
    const auto dir = unicode.path() / "games";
    fs::create_directory(dir);
    ZipInstallService legacy(unicode.path());
    auto unicode_zip = [&](std::string_view path, bool stale) {
      const std::string raw = "\xb4\xe6\xb5\xb5/rpg_core.js";
      const auto crc = crc32(0, reinterpret_cast<const Bytef*>(raw.data()), raw.size()) + stale;
      std::string extra("up", 2);
      extra.push_back(static_cast<char>(5 + path.size()));
      extra.append("\0\1", 2);
      for (unsigned shift = 0; shift < 32; shift += 8) extra.push_back(static_cast<char>(crc >> shift));
      extra.append(path);
      auto zip = zipOpen64((dir / "god.zip").string().c_str(), APPEND_STATUS_CREATE);
      NXRPG_CHECK(zip != nullptr);
      if (!zip) return;
      NXRPG_CHECK(zipOpenNewFileInZip64(zip, raw.c_str(), nullptr, nullptr, 0, extra.data(), extra.size(),
                                        nullptr, 0, 0, 0) == ZIP_OK);
      NXRPG_CHECK(zipWriteInFileInZip(zip, "js", 2) == ZIP_OK);
      NXRPG_CHECK(zipCloseFileInZip(zip) == ZIP_OK);
      NXRPG_CHECK(zipClose(zip, nullptr) == ZIP_OK);
      NXRPG_CHECK(legacy.start("god.zip"));
      return;
    };
    unicode_zip("../escape", false);
    NXRPG_CHECK(finish(legacy) == Result::UnsafeEntry);
    NXRPG_CHECK(!fs::exists(dir / "escape"));
    unicode_zip("js/rpg_core.js", true);
    NXRPG_CHECK(finish(legacy) == Result::InvalidZip);
    unicode_zip("js/rpg_core.js", false);
    NXRPG_CHECK(finish(legacy) == Result::Installed);
    NXRPG_CHECK(fs::is_regular_file(dir / "god/js/rpg_core.js"));
    nxrpg::test::TempDir separate("zip_install_wrapped");
    const auto wrapped_games = separate.path() / "games";
    fs::create_directory(wrapped_games);
    // No directory records, mixed-language wrapper and nested resource paths.
    write_zip(wrapped_games / "().zip", {{"テスト(内层)/Game.ini", "[Game]\nLibrary=RGSS301.dll\nTitle=Test\n"},
                                 {"テスト(内层)/Data/Scripts.rvdata2", "scripts"},
                                 {"テスト(内层)/Graphics/人物/立绘.png", "png"}});
    ZipInstallService direct(separate.path());
    NXRPG_CHECK(direct.start("().zip"));
    NXRPG_CHECK(finish(direct) == Result::Installed);
    NXRPG_CHECK(fs::is_regular_file(wrapped_games / "()/Data/Scripts.rvdata2"));
    NXRPG_CHECK(fs::is_regular_file(wrapped_games / "()/Graphics/人物/立绘.png"));
    NXRPG_CHECK(!fs::exists(wrapped_games / "()/テスト(内层)"));
  }
#endif
  nxrpg::test::write_bytes(games / ".nxrpg-mtp-upload.zip", "partial");
  nxrpg::test::write_bytes(games / ".nxrpg-transfer-upload.zip", "partial");
  nxrpg::test::write_bytes(games / "other.zip.tmp", "partial");
  fs::create_directory(games / "Directory.zip");
  write_zip(games / "MV.ZIP", {{"Wrapper/", ""}, {"Wrapper/www/js/rpg_core.js", "// mv"},
      {"Wrapper/www/data/System.json", R"({"gameTitle":"Installed MV"})"},
      {"Wrapper/.nxrpg-archive/README.txt", "original game note"}, {"README.txt", "archive note"}});
  NXRPG_CHECK(installer.pending() == std::vector<std::string>{"MV.ZIP"});
  NXRPG_CHECK(!installer.remove_installed_archive("MV.ZIP"));
  NXRPG_CHECK(install("MV.ZIP") == Result::Installed);
  const auto status = installer.status();
  NXRPG_CHECK(status.library_revision == 1 && status.source_removed);
  NXRPG_CHECK(status.installed && status.installed->folder == "MV" &&
              status.installed->engine == nxrpg::EngineKind::Rmmv);
  ZipInstallService restarted(root);
  NXRPG_CHECK(restarted.archives().empty());
  NXRPG_CHECK(restarted.pending().empty());
  NXRPG_CHECK(!fs::exists(games / "MV.ZIP"));
  NXRPG_CHECK(fs::is_regular_file(games / "MV/www/js/rpg_core.js"));
  NXRPG_CHECK(!fs::exists(games / "MV/Wrapper"));
  std::string note;
  std::getline(std::ifstream(games / "MV/.nxrpg-archive/README.txt"), note);
  NXRPG_CHECK(note == "original game note");
  std::getline(std::ifstream(games / "MV/.nxrpg-archive-2/README.txt"), note);
  NXRPG_CHECK(note == "archive note");

  nxrpg::launcher::LibraryService library(root);
  auto entries = library.load_or_refresh_entries();
  NXRPG_CHECK(entries.size() == 1);
  if (!entries.empty()) {
    const auto& game = entries.front().game;
    NXRPG_CHECK(game.engine == nxrpg::EngineKind::Rmmv);
    NXRPG_CHECK(game.id == nxrpg::EngineDetector::compute_game_id("MV"));
    NXRPG_CHECK(game.content_root.ends_with("/MV/www"));
    const auto save = root / "saves" / game.id / "file1.rpgsave";
    nxrpg::test::write_bytes(save, "original save");
    write_zip(games / "MV.ZIP", {{"replacement.bin", "another ZIP"}});
    NXRPG_CHECK(install("MV.ZIP") == Result::DestinationExists);
    NXRPG_CHECK(!restarted.remove_installed_archive("MV.ZIP"));
    NXRPG_CHECK(fs::file_size(save) == 13);
    NXRPG_CHECK(fs::is_regular_file(games / "MV/www/js/rpg_core.js"));
  }

  const auto old_save = root / "saves" / nxrpg::EngineDetector::compute_game_id("SaveOnly") / "Save01.lsd";
  nxrpg::test::write_bytes(old_save, "existing save");
  write_zip(games / "SaveOnly.zip", {{"RPG_RT.ldb", "\x0B" "LcfDataBase"},
      {"RPG_RT.lmt", "\x0A" "LcfMapTree"}}, 0);
  NXRPG_CHECK(install("SaveOnly.zip") == Result::DestinationExists);
  NXRPG_CHECK(!fs::exists(games / "SaveOnly"));
  NXRPG_CHECK(fs::file_size(old_save) == 13);

  write_zip(games / "2K.zip", {{"RPG_RT.ldb", "\x0B" "LcfDataBase"},
      {"RPG_RT.lmt", "\x0A" "LcfMapTree"}}, 0);
  NXRPG_CHECK(install("2K.zip") == Result::Installed);
  write_zip(games / "RGSS.zip", {{"Game.ini", "[Game]\nLibrary=RGSS202E.dll\nTitle=Test\n"},
      {"Data/Scripts.rvdata", "scripts"}});
  NXRPG_CHECK(install("RGSS.zip") == Result::Installed);
  write_zip(games / "MZ.zip", {{"js/rmmz_core.js", "// mz"},
      {"data/System.json", R"({"gameTitle":"Installed MZ"})"}});
  NXRPG_CHECK(install("MZ.zip") == Result::Installed);
  const auto refreshed = library.load_or_refresh_entries();
  NXRPG_CHECK(refreshed.size() == 4);
  bool found_mz = false;
  for (const auto& entry : refreshed) {
    if (entry.game.engine == nxrpg::EngineKind::Rmmz) {
      found_mz = entry.game.id == nxrpg::EngineDetector::compute_game_id("MZ");
    }
  }
  NXRPG_CHECK(found_mz);

  // Old receipts remain usable after restart, but a changed source or missing
  // destination must make the manual delete action unavailable.
  const auto legacy = games / "MV.ZIP";
  const auto receipt = root / "cache/zip-installs" / (nxrpg::EngineDetector::compute_game_id("MV") + ".json");
  auto legacy_record = nxrpg::JsonValue::make_object();
  legacy_record.set("schemaVersion", std::int64_t{1});
  legacy_record.set("archive", "MV.ZIP");
  legacy_record.set("archiveSize", static_cast<std::int64_t>(fs::file_size(legacy)));
  legacy_record.set("archiveMtime", std::to_string(fs::last_write_time(legacy).time_since_epoch().count()));
  legacy_record.set("title", "Installed MV");
  legacy_record.set("engine", "rmmv");
  nxrpg::test::write_bytes(receipt, legacy_record.dump(false));
  const auto recognized = restarted.archives();
  NXRPG_CHECK(recognized.size() == 2);  // MV.ZIP plus the SaveOnly conflict
  const auto old = std::ranges::find(recognized, "MV.ZIP", &ZipInstallService::Archive::name);
  NXRPG_CHECK(old != recognized.end() && old->installed == status.installed);
  fs::rename(games / "MV", games / "MovedMV");
  NXRPG_CHECK(!restarted.remove_installed_archive("MV.ZIP") && fs::is_regular_file(legacy));
  fs::rename(games / "MovedMV", games / "MV");
  const auto original_mtime = fs::last_write_time(legacy);
  fs::last_write_time(legacy, original_mtime + 1h);
  NXRPG_CHECK(!restarted.remove_installed_archive("MV.ZIP") && fs::is_regular_file(legacy));
  fs::last_write_time(legacy, original_mtime);
  NXRPG_CHECK(!restarted.remove_installed_archive("games/MV.ZIP"));
  NXRPG_CHECK(restarted.remove_installed_archive("MV.ZIP"));
  NXRPG_CHECK(!fs::exists(legacy) && !fs::exists(receipt));
  NXRPG_CHECK(fs::is_regular_file(games / "MV/www/js/rpg_core.js"));
  NXRPG_CHECK(fs::is_regular_file(root / "saves" / nxrpg::EngineDetector::compute_game_id("MV") / "file1.rpgsave"));

#ifdef NXRPG_TEST_FILE_FAILURES
  write_zip(games / "WriteFailed.zip", {{"js/rpg_core.js", "// MV"}});
  const auto before_write = installer.status().library_revision;
  for (int nth : {1, 2}) {  // the marker, then the background writer
    fail_sync_at.store(nth);
    NXRPG_CHECK(install("WriteFailed.zip") == Result::IoError);
    NXRPG_CHECK(fail_sync_at.load() == 0);
  }
  NXRPG_CHECK(installer.status().library_revision == before_write && !fs::exists(games / "WriteFailed"));

  write_zip(games / "Kept.zip", {{"js/rpg_core.js", "// MV"},
      {"data/System.json", R"({"gameTitle":"Published before cleanup"})"}});
  block_archive_removal.store(true);
  const auto revision = installer.status().library_revision;
  NXRPG_CHECK(install("Kept.zip") == Result::Installed);
  block_archive_removal.store(false);
  const auto published = installer.status();
  NXRPG_CHECK(!published.source_removed && published.library_revision == revision + 1 &&
              published.installed && published.installed->title == "Published before cleanup");
  const auto retained = restarted.archives();
  const auto kept = std::ranges::find(retained, "Kept.zip", &ZipInstallService::Archive::name);
  NXRPG_CHECK(kept != retained.end() && kept->installed == published.installed && !kept->pending());
  NXRPG_CHECK(restarted.remove_installed_archive("Kept.zip"));
  NXRPG_CHECK(!fs::exists(games / "Kept.zip") && fs::is_regular_file(games / "Kept/js/rpg_core.js"));
#endif

  // Use the process's C locale during installation, as on launcher startup.
  std::setlocale(LC_CTYPE, "C.UTF-8");
  write_7z(games / "Wrapped.7Z", {{"Wrapper/www/js/rpg_core.js", "// MV"},
      {"Wrapper/www/img/标题.png", "abc"}, {"Wrapper/www/empty", ""}});
  std::setlocale(LC_CTYPE, "C");
  nxrpg::test::write_bytes(games / "Legacy.RaR", rar4);
  nxrpg::test::write_bytes(games / "Modern.rar", rar5);
  nxrpg::test::write_bytes(games / ".nxrpg-transfer-upload.7z", "partial");
  nxrpg::test::write_bytes(games / "Split.7z.001", "partial");
  nxrpg::test::write_bytes(games / "Other.rar.tmp", "partial");
  const std::vector<std::string> archives{"Legacy.RaR", "Modern.rar", "Wrapped.7Z"};
  auto expected = archives;
#ifdef NXRPG_TEST_FILE_FAILURES
  expected.push_back("WriteFailed.zip");  // The failed write kept this source for retry.
#endif
  NXRPG_CHECK(installer.pending() == expected);
  for (const auto& filename : archives) {
    NXRPG_CHECK(install(filename) == Result::Installed);
    const auto info = installer.status();
    NXRPG_CHECK(info.installed && info.installed->engine == nxrpg::EngineKind::Rmmv);
    NXRPG_CHECK(info.source_removed && info.total == info.extracted && info.total != 0);
    NXRPG_CHECK(fs::is_regular_file(games / fs::path(filename).stem() / "www/js/rpg_core.js"));
  }
  NXRPG_CHECK(fs::is_regular_file(games / u8"Wrapped/www/img/标题.png"));
  NXRPG_CHECK(fs::is_regular_file(games / "Wrapped/www/empty"));
  nxrpg::test::write_bytes(games / "Modern.7z", "ignored because the target exists");
  NXRPG_CHECK(install("Modern.7z") == Result::DestinationExists);
  auto part = std::string(rar5);
  part.replace(8, 8, "\x53\x2a\x34\x45\x03\x01\x00\x01", 8); // RAR5 main header with VOLUME set
  nxrpg::test::write_bytes(games / "Volume.part1.rar", part);
  NXRPG_CHECK(install("Volume.part1.rar") == Result::InvalidZip);
  auto broken = std::string(rar5);
  broken[broken.find("// MV")] = 'X';
  nxrpg::test::write_bytes(games / "Broken.rar", broken);
  NXRPG_CHECK(install("Broken.rar") == Result::InvalidZip);
  NXRPG_CHECK(!fs::exists(games / "Broken"));
  write_zip(games / "Renamed.7z", {{"js/rpg_core.js", "// MV"}});
  NXRPG_CHECK(install("Renamed.7z") == Result::InvalidZip);
  write_7z(games / "Bad.7z", {{"www/js/rpg_core.js", "// MV"}, {"../outside", "bad"}});
  NXRPG_CHECK(install("Bad.7z") == Result::UnsafeEntry);
  NXRPG_CHECK(!fs::exists(games / "outside") && !fs::exists(games / "Bad"));
  write_7z(games / "NoGame.7z", {{"note.txt", "no game"}});
  NXRPG_CHECK(install("NoGame.7z") == Result::UnsupportedGame);
  NXRPG_CHECK(!fs::exists(games / "NoGame"));

  write_zip(games / "Corrupt.zip", {{"data.bin", "crc fixture contents"}}, 0);
  const auto damaged = games / "Corrupt.zip";
  std::ifstream input(damaged, std::ios::binary);
  std::string bytes((std::istreambuf_iterator<char>(input)), {});
  input.close();
  const auto payload = bytes.find("crc fixture contents");
  NXRPG_CHECK(payload != std::string::npos);
  if (payload != std::string::npos) bytes[payload] = 'X';
  nxrpg::test::write_bytes(damaged, bytes);
  NXRPG_CHECK(install("Corrupt.zip") == Result::InvalidZip);
  NXRPG_CHECK(!fs::exists(games / "Corrupt"));

  write_zip(games / "BadPath.zip", {{"folder/../data.bin", "invalid path"}});
  NXRPG_CHECK(install("BadPath.zip") == Result::UnsafeEntry);
  NXRPG_CHECK(!fs::exists(games / "BadPath"));

  // The final directory exists during extraction, but neither library scan
  // may expose it (including when the old cached entry still exists).
  const auto marker = games / "MV" / nxrpg::EngineDetector::install_marker;
  nxrpg::test::write_bytes(marker, "");
  for (const bool force : {false, true}) {
    const auto visible = library.load_or_refresh_entries(force);
    NXRPG_CHECK(std::ranges::none_of(visible, [](const auto& item) {
      return item.game.id == nxrpg::EngineDetector::compute_game_id("MV");
    }));
  }
  fs::remove(marker);
  write_zip(games / "Reserved.zip", {{"js/rpg_core.js", "// MV"}, {".nxrpg-incomplete", "fake"}});
  NXRPG_CHECK(install("Reserved.zip") == Result::UnsafeEntry);
  NXRPG_CHECK(!fs::exists(games / "Reserved"));
  write_zip(games / "Duplicate.zip", {{"js/rpg_core.js", "original"}, {"js/rpg_core.js", "replacement"}});
  NXRPG_CHECK(install("Duplicate.zip") == Result::UnsafeEntry);
  NXRPG_CHECK(!fs::exists(games / "Duplicate"));
  write_zip(games / "SameName.zip", {{"Wrapper/www/js/rmmz_core.js", "// MZ"}, {"Wrapper/Wrapper/file", "data"}});
  NXRPG_CHECK(install("SameName.zip") == Result::Installed);
  NXRPG_CHECK(fs::is_regular_file(games / "SameName/Wrapper/file"));
  NXRPG_CHECK(!fs::exists(games / "SameName" / nxrpg::EngineDetector::install_marker));

  const std::string exact(512 * 1024, 'b');
  const std::string over = exact + exact + "tail";
  // Expand the synthetic RAR4 STORE entry across multiple writer buffers.
  // The final checksum must still be consumed after an exact chunk boundary.
  std::string stored(rar4);
  const auto patch = [&](unsigned offset, unsigned size, unsigned value) {
    for (unsigned i = 0; i < size; ++i) stored[offset + i] = static_cast<char>(value >> (i * 8));
  };
  const auto payload4 = exact + exact + exact + exact + exact;
  stored.replace(70, 5, payload4);
  patch(27, 4, payload4.size());  // packed and unpacked sizes
  patch(31, 4, payload4.size());
  patch(36, 4, crc32(0, reinterpret_cast<const Bytef*>(payload4.data()), payload4.size()));
  patch(20, 2, crc32(0, reinterpret_cast<const Bytef*>(stored.data() + 22), 48));
  nxrpg::test::write_bytes(games / "Blocks.rar", stored);
  NXRPG_CHECK(install("Blocks.rar") == Result::Installed);
  std::ifstream unpacked4(games / "Blocks/www/js/rpg_core.js", std::ios::binary);
  NXRPG_CHECK(std::string(std::istreambuf_iterator<char>(unpacked4), {}) == payload4);
  stored[70 + payload4.size() - 1] ^= 1;
  nxrpg::test::write_bytes(games / "LateCrc.rar", stored);
  NXRPG_CHECK(install("LateCrc.rar") == Result::InvalidZip);
  NXRPG_CHECK(!fs::exists(games / "LateCrc"));

  write_zip(games / "Boundary.zip", {{"js/rpg_core.js", "// MV"}, {"a", exact}, {"b", ""}, {"c", over}});
  NXRPG_CHECK(install("Boundary.zip") == Result::Installed);
  for (const auto& [name, content] : {std::pair{"a", exact}, std::pair{"b", std::string{}}, std::pair{"c", over}}) {
    std::ifstream file(games / "Boundary" / name, std::ios::binary);
    NXRPG_CHECK(file && std::string(std::istreambuf_iterator<char>(file), {}) == content);
  }
  const auto interrupted = games / "Interrupted";
  nxrpg::test::write_bytes(interrupted / nxrpg::EngineDetector::install_marker, "");
  nxrpg::test::write_bytes(interrupted / "nested/js/rpg_core.js", "// MV");
  write_zip(games / "Interrupted.zip", {{"js/rpg_core.js", "// replacement"}});
  const auto list = installer.archives();
  const auto partial = std::ranges::find(list, "Interrupted.zip", &ZipInstallService::Archive::name);
  NXRPG_CHECK(partial != list.end() && partial->incomplete && !partial->pending() && !partial->installed);
  NXRPG_CHECK(!installer.remove_installed_archive("Interrupted.zip"));
  NXRPG_CHECK(install("Interrupted.zip") == Result::DestinationExists);
  NXRPG_CHECK(fs::file_size(interrupted / "nested/js/rpg_core.js") == 5);
  for (const bool force : {true, false}) {
    const auto visible = library.load_or_refresh_entries(force);
    NXRPG_CHECK(std::ranges::none_of(visible, [](const auto& item) {
      return item.game.game_path.find("/Interrupted/") != std::string::npos;
    }));
  }

  const std::string large(32 * 1024 * 1024, 'x');
  write_zip(games / "Cancel.zip", {{"large.bin", large}});
  write_7z(games / "Cancel.7z", {{"large.bin", large}});
  for (const auto* name : {"Cancel.zip", "Cancel.7z"}) {
    NXRPG_CHECK(installer.start(name));
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (installer.status().result == Result::Installing && installer.status().file.empty() &&
           std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
    NXRPG_CHECK(fs::file_size(games / "Cancel" / nxrpg::EngineDetector::install_marker) == 0);
    for (const auto& entry : fs::directory_iterator(games)) {
      NXRPG_CHECK(!entry.path().filename().string().starts_with(".nxrpg-install-"));
    }
    installer.cancel();
    NXRPG_CHECK(finish(installer) == Result::Cancelled);
    NXRPG_CHECK(fs::is_regular_file(games / name));
    NXRPG_CHECK(!fs::exists(games / "Cancel"));
  }
  for (const auto& entry : fs::directory_iterator(games)) {
    NXRPG_CHECK(!entry.path().filename().string().starts_with(".nxrpg-install-"));
  }
  return nxrpg::test::finish();
}
