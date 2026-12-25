#include "launcher/services/library_service.hpp"
#include "launcher/services/zip_install_service.hpp"
#include "nxrpg/json.hpp"
#include "test_common.hpp"
#include "nxrpg/paths.hpp"
#ifndef _WIN32
#include "../launcher/src/sd_io.h"
#endif

#include <archive.h>
#include <archive_entry.h>
#include <minizip/zip.h>

#include <clocale>
#ifdef NXRPG_TEST_FILE_FAILURES
#include <dirent.h>
#endif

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
std::atomic<bool> fail_cleanup{false};
std::atomic<bool> fail_after_create{false};
std::atomic<int> probe_failure{0};
std::atomic<bool> hide_entry{false};
}

extern "C" dirent* __real_readdir(DIR*);
extern "C" dirent* __wrap_readdir(DIR* dir) {
  auto* item = __real_readdir(dir);
  if (item && std::string_view(item->d_name) == "テスト" && hide_entry.exchange(false)) return __real_readdir(dir);
  return item;
}

extern "C" FILE* __real_fopen(const char*, const char*);
extern "C" FILE* __wrap_fopen(const char* path, const char* mode) {
  if (std::string_view(path).ends_with("/確認.png") && std::string_view(mode) == "wbx") {
    const auto failure = probe_failure.exchange(0);
    if (failure) {
      if (failure == 2) {
        if (auto* created = __real_fopen(path, mode)) std::fclose(created);
      }
      errno = ENOENT;
      return nullptr;
    }
  }
  auto* file = __real_fopen(path, mode);
  if (file && std::string_view(path).ends_with("/blocked.bin") && fail_after_create.exchange(false)) {
    std::fclose(file);
    errno = ENOENT;  // File was created, but no write handle was returned.
    return nullptr;
  }
  return file;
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
  if (fail_cleanup.load() && std::string_view(path).ends_with("/blocked.bin")) {
    errno = EACCES;
    return -1;
  }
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

// Reuse the RAR4 STORE header with new names, payloads and checksums.
void write_rar(const fs::path& path, std::initializer_list<std::pair<std::string, std::string>> files) {
  std::string bytes(rar4.substr(0, 20));
  for (const auto& [name, data] : files) {
    std::string header(rar4.substr(20, 32));
    auto patch = [&](unsigned pos, unsigned size, unsigned value) {
      for (unsigned i = 0; i < size; ++i) header[pos + i] = static_cast<char>(value >> (8 * i));
    };
    header += name;
    patch(5, 2, header.size());
    patch(7, 4, data.size());
    patch(11, 4, data.size());
    patch(16, 4, crc32(0, reinterpret_cast<const Bytef*>(data.data()), data.size()));
    patch(26, 2, name.size());
    patch(0, 2, crc32(0, reinterpret_cast<const Bytef*>(header.data() + 2), header.size() - 2));
    bytes += header + data;
  }
  bytes += rar4.substr(75);
  nxrpg::test::write_bytes(path, bytes);
}

void write_7z(const fs::path& path, std::initializer_list<std::pair<const char*, std::string_view>> files) {
#ifdef __linux__
  const auto utf8 = newlocale(LC_CTYPE_MASK, "C.UTF-8", nullptr);
  const auto previous = uselocale(utf8);
#endif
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
#ifdef __linux__
  uselocale(previous);
  if (utf8) freelocale(utf8);
#endif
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
  {
    nxrpg::test::TempDir card("map_install");
    const auto dir = card.path() / "games";
    fs::create_directory(dir);
    ZipInstallService service(card.path());
    write_zip(dir / "M.zip", {{"外层/www/js/rpg_core.js", "mv"}, {"外层/www/图/かな.png", "asset"}});
    write_7z(dir / "Z.7z", {{"js/rmmz_core.js", "mz"}, {"img/图片.png", "asset"}});
    const auto long_path = "www/" + std::string(220, 'a') + ".png";
    write_rar(dir / "R.rar", {{"www/js/rpg_core.js", "mv"}, {long_path, "asset"}});
    for (const auto file : {"M.zip", "Z.7z", "R.rar"}) {
      NXRPG_CHECK(service.start(file, ZipInstallService::Mode::Compatible, {}, "星海") && finish(service) == Result::Installed);
      const auto installed = service.status().installed;
      NXRPG_CHECK(installed && installed->title == "星海" && installed->folder.starts_with("g_"));
      if (!installed) continue;
      const auto dest = dir / installed->folder;
      NXRPG_CHECK(fs::exists(dest / ".nxrpg-paths.json") && fs::exists(dir / file));
      bool found = false;
      for (const auto& item : fs::directory_iterator(dest / ".nxrpg-data"))
        if (item.is_regular_file() && item.file_size() == 5) found = true;
      NXRPG_CHECK(found);
    }
    for (bool newer : {false, true}) {
      const auto archive = newer ? "L3.zip" : "L2.zip";
      write_zip(dir / archive, {{"外层/RPG_RT.ldb", "ldb"}, {"外层/RPG_RT.lmt", "lmt"},
          {"外层/RPG_RT.ini", newer ? "[RPG_RT]\nEngine=2003\n" : "[RPG_RT]\n"}, {"外层/Picture/图/雲.png", "asset"}});
      NXRPG_CHECK(service.start(archive, ZipInstallService::Mode::Compatible) && finish(service) == Result::Installed);
      const auto lcf = service.status().installed;
      NXRPG_CHECK(lcf && lcf->engine == (newer ? nxrpg::EngineKind::Rm2k3 : nxrpg::EngineKind::Rm2k));
      if (lcf) NXRPG_CHECK(fs::file_size(dir / lcf->folder / ".nxrpg-data/f1.png") == 5);
    }
    write_zip(dir / "Mixed.zip", {{"js/rpg_core.js", "mv"}, {"Data/Scripts.rxdata", "xp"}});
    NXRPG_CHECK(service.start("Mixed.zip", ZipInstallService::Mode::Compatible) && finish(service) == Result::UnsupportedGame);
    write_zip(dir / "Bad.zip", {{"js/rpg_core.js", "mv"}, {".NXRPG-PATHS.JSON", "override"}});
    NXRPG_CHECK(service.start("Bad.zip") && finish(service) == Result::UnsafeEntry);
    NXRPG_CHECK(!fs::exists(dir / "Bad"));
    write_zip(dir / "X.zip", {{"Data/Scripts.rxdata", "xp"}, {"Game.ini", "[Game]"}});
    NXRPG_CHECK(service.start("X.zip", ZipInstallService::Mode::Compatible) && finish(service) == Result::Installed);
    write_zip(dir / "Ace.zip", {{"日文/冒険.rgss3a", "archive"}, {"日文/冒険.ini", "[Game]\nTitle=Star\n"}, {"日文/Graphics/図.png", "asset"}});
    NXRPG_CHECK(service.start("Ace.zip", ZipInstallService::Mode::Compatible) && finish(service) == Result::Installed);
    const auto ace = service.status().installed;
    NXRPG_CHECK(ace && ace->engine == nxrpg::EngineKind::Rmvxa && ace->title == "Ace");
    NXRPG_CHECK(!fs::exists(dir / "X") && fs::exists(dir / "X.zip"));
  }
  {
    nxrpg::test::TempDir titles("auto_install");
    const auto dir = titles.path() / "games";
    fs::create_directory(dir);
    ZipInstallService service(titles.path());
    write_zip(dir / "Game.zip", {{"www/js/rpg_core.js", "// MV"},
        {"www/data/System.json", R"({"gameTitle":"星海物语"})"}});
    NXRPG_CHECK(service.start("Game.zip") && finish(service) == Result::Installed);
    NXRPG_CHECK(fs::exists(dir / u8"星海物语/www/js/rpg_core.js") && !fs::exists(dir / "Game"));
  }
  {
    nxrpg::test::TempDir nested("nested_titles");
    const auto dir = nested.path() / "games";
    fs::create_directory(dir);
    ZipInstallService service(nested.path());
    write_rar(dir / "R.rar", {{"a/b/c/www/js/rpg_core.js", "mv"},
        {"a/b/c/www/data/System.json", R"({"gameTitle":"RAR title"})"}, {"a/note.txt", "extra"}});
    write_7z(dir / "Z.7z", {{"one/two/js/rmmz_core.js", "mz"},
        {"one/two/data/System.json", R"({"gameTitle":"7z title"})"}});
    NXRPG_CHECK(service.start("R.rar") && finish(service) == Result::Installed);
    NXRPG_CHECK(fs::exists(dir / "RAR title/www/js/rpg_core.js") && fs::exists(dir / "RAR title/.nxrpg-archive/note.txt"));
    NXRPG_CHECK(service.start("Z.7z") && finish(service) == Result::Installed);
    NXRPG_CHECK(fs::exists(dir / "7z title/js/rmmz_core.js"));
  }
  {
    nxrpg::test::TempDir copies("auto_copies");
    const auto dir = copies.path() / "games";
    fs::create_directory(dir);
    ZipInstallService service(copies.path());
    for (auto title : {"星海物语", "星海物语 (2)", "星海物语 (3)"}) {
      write_zip(dir / "Game.zip", {{"js/rmmz_core.js", "mz"}, {"data/System.json", R"({"gameTitle":"星海物语:?*.."})"}});
      NXRPG_CHECK(service.start("Game.zip") && finish(service) == Result::Installed);
      NXRPG_CHECK(fs::is_regular_file(dir / fs::u8path(title) / "js/rmmz_core.js"));
    }
    nxrpg::test::write_bytes(dir / "Book", "file");
    nxrpg::test::write_bytes(copies.path() / "saves" / nxrpg::EngineDetector::compute_game_id("Book (2)") / "data", "save");
    nxrpg::test::write_bytes(copies.path() / "config/games" / (nxrpg::EngineDetector::compute_game_id("Book (3)") + ".keys.json"), "{}");
    NXRPG_CHECK(service.unique_folder("Book") == "Book (4)");
    NXRPG_CHECK(service.unique_folder("Book!") == "Book!");
    NXRPG_CHECK(service.unique_folder("..").empty() && service.unique_folder("CON").empty());
  }
  {
    using E = nxrpg::EngineKind;
    nxrpg::test::TempDir engines("title_engines");
    const auto dir = engines.path() / "games";
    fs::create_directory(dir);
    ZipInstallService service(engines.path());
    const auto check = [&](E engine, const std::string& title) {
      const auto proposal = service.propose("Game.zip", std::atomic<bool>{false});
      NXRPG_CHECK(proposal.folder == title && !fs::exists(dir / fs::u8path(title)));
      NXRPG_CHECK(service.start("Game.zip") && finish(service) == Result::Installed);
      const auto game = service.status().installed;
      NXRPG_CHECK(game && game->engine == engine && game->folder == title && game->title == title);
    };
    write_zip(dir / "Game.zip", {{"RPG_RT.ldb", "ldb"}, {"RPG_RT.lmt", "lmt"},
      {"RPG_RT.ini", "[RPG_RT]\nTitle=Other\nGameTitle=古城\n"}});
    check(E::Rm2k, "古城");
    write_zip(dir / "Game.zip", {{"outer/inner/RPG_RT.ldb", "ldb"}, {"outer/inner/RPG_RT.lmt", "lmt"},
      {"outer/inner/RPG_RT.ini", "[RPG_RT]\nEngine=2003\nGameTitle=风之谷\n"}});
    check(E::Rm2k3, "风之谷");
    write_zip(dir / "Game.zip", {{"Data/Scripts.rxdata", "xp"},
      {"Game.ini", "[Game]\nLibrary=RGSS104E.dll\nTitle=\xB2\xE2\xCA\xD4\xD3\xCE\xCF\xB7\n"}});
    check(E::Rmxp, "测试游戏");
    write_zip(dir / "Game.zip", {{"Data/Scripts.rvdata", "vx"}, {"Game.ini", "[Game]\nTitle=远航\n"}});
    check(E::Rmvx, "远航");
    write_zip(dir / "Game.zip", {{"Data/Scripts.rvdata2", "ace"},
      {"Game.ini", "[Game]\nLibrary=RGSS301.dll\nTitle=\x83\x65\x83\x58\x83\x67\n"}});
    check(E::Rmvxa, "テスト");
    write_zip(dir / "Game.zip", {{"Game.ini", "[Game]\nTitle=Unrelated"}, {"package.json", R"({"window":{"title":"Wrong"}})"},
      {"www/js/rpg_core.js", "mv"}, {"www/data/System.json", R"({"gameTitle":"\\C[2]海风"})"}});
    check(E::Rmmv, "海风");
    write_zip(dir / "Game.zip", {{"js/rmmz_core.js", "mz"}, {"DATA/SYSTEM.JSON", R"({"gameTitle":"繁星"})"}});
    check(E::Rmmz, "繁星");
    write_zip(dir / "Game.zip", {{"www/js/rpg_core.js", "mv"}, {"www/data/System.json", "{broken"},
      {"package.json", R"({"window":{"title":"月光"}})"}, {"www/index.html", "<title>Wrong</title>"}});
    check(E::Rmmv, "月光");
    write_zip(dir / "Game.zip", {{"js/rmmz_core.js", "mz"}, {"package.json", R"({"name":"internal-id"})"},
      {"index.html", "<TITLE>Sea &amp; Sky</TITLE>"}});
    check(E::Rmmz, "Sea & Sky");
    write_zip(dir / "Game.zip", {{"js/rmmz_core.js", "mz"}, {"data/System.json", "not json"}});
    check(E::Rmmz, "Game");
    write_zip(dir / "Game.zip", {{"js/rmmz_core.js", "mz"}, {"data/System.json", R"({"gameTitle":"..."})"}});
    NXRPG_CHECK(service.propose("Game.zip", std::atomic<bool>{false}).folder == "Game (2)");
    NXRPG_CHECK(service.start("Game.zip", ZipInstallService::Mode::Automatic, {}, "古城") &&
                finish(service) == Result::Installed && fs::exists(dir / u8"古城 (2)/js/rmmz_core.js"));
  }
  {
    nxrpg::test::TempDir card("title_priority");
    auto root = card.path() / "games/g_abcdef";
    nxrpg::test::write_bytes(root / "www/js/rpg_core.js", "mv");
    nxrpg::test::write_bytes(root / "www/data/System.json", R"({"gameTitle":"月光 ■F5"})");
    nxrpg::launcher::LibraryService lib(card.path());
    auto row = lib.load_or_refresh_entries(true).at(0);
    NXRPG_CHECK(row.title() == "月光 ■F5");
    nxrpg::test::write_bytes(root / ".nxrpg-paths.json", R"({"schemaVersion":1,"title":"月光","entries":[]})");
    row = lib.load_or_refresh_entries(false).at(0);
    NXRPG_CHECK(row.title() == "月光" && row.game.title == "月光 ■F5");
    nxrpg::test::write_bytes(card.path() / "config/games" / (row.game.id + ".json"), R"({"schemaVersion":1,"displayTitle":"收藏名"})");
    NXRPG_CHECK(lib.load_or_refresh_entries(true).at(0).title() == "收藏名");
    nxrpg::test::write_bytes(card.path() / "config/games" / (row.game.id + ".json"), R"({"schemaVersion":1})");
    NXRPG_CHECK(lib.load_or_refresh_entries(false).at(0).title() == "月光");
    nxrpg::test::write_bytes(root / ".nxrpg-paths.json", "broken");
    NXRPG_CHECK(lib.load_or_refresh_entries(false).at(0).title() == "月光 ■F5");
  }
  {
    nxrpg::test::TempDir old("installed_titles");
    const auto root = old.path() / "games/Existing";
    nxrpg::test::write_bytes(root / "www/js/rpg_core.js", "mv");
    nxrpg::test::write_bytes(root / "www/index.html", "<html></html>");
    nxrpg::launcher::LibraryService library(old.path());
    const auto before = library.load_or_refresh_entries(true);
    NXRPG_CHECK(before.size() == 1 && before[0].title() == "Existing");
    const auto id = nxrpg::EngineDetector::compute_game_id("Existing");
    const auto save = old.path() / "saves" / id / "save.bin";
    nxrpg::test::write_bytes(save, "keep");
    nxrpg::test::write_bytes(root / "www/index.html", "<title>旧游戏</title>");
    const auto after = library.load_or_refresh_entries();
    NXRPG_CHECK(after.size() == 1 && after[0].title() == "旧游戏" && after[0].game.id == id);
    NXRPG_CHECK(fs::exists(root / "www/js/rpg_core.js") && fs::file_size(save) == 4);
  }
#ifndef _WIN32
  {
    char buffer[0x301];
    for (const std::string leaf : {"中文目录", "音乐 ~测试~", "校验 - リネーム.bin", "英語と中文🌙"}) {
      const auto path = nxrpg::paths::from_utf8("sdmc:/switch/nx.rpg/games") / nxrpg::paths::from_utf8(leaf);
      const auto expected = "/switch/nx.rpg/games/" + leaf;
      std::fill_n(buffer, sizeof buffer, 'X');
      NXRPG_CHECK(!sd_pack_path(path.c_str(), buffer, sizeof buffer));
      NXRPG_CHECK(buffer == expected && std::all_of(buffer + expected.size(), buffer + sizeof buffer,
                                                 [](char ch) { return ch == 0; }));
    }
    auto boundary = "sdmc:/" + std::string(764, 'a') + "中";
    NXRPG_CHECK(!sd_pack_path(boundary.c_str(), buffer, sizeof buffer) && buffer[768] == 0);
    boundary += 'b';
    NXRPG_CHECK(sd_pack_path(boundary.c_str(), buffer, sizeof buffer) && errno == ENAMETOOLONG);
    for (const char* bad : {"sdmc:relative", "/missing-device", "sdmc:/../file", "sdmc:/x//y", "sdmc:/x:y"})
      NXRPG_CHECK(sd_pack_path(bad, buffer, sizeof buffer) && errno == EINVAL);
  }
#endif
  nxrpg::test::TempDir fixture("zip_install");
  const auto root = fixture.path();
  const auto games = root / "games";
  fs::create_directory(games);
  ZipInstallService installer(root);
  nxrpg::test::write_bytes(root / ".nxrpg-check-existing/keep", "old");
  const auto report = installer.check_storage();
  NXRPG_CHECK(report.passed() && !report.has_native && report.rows.size() == 11);
  {
    nxrpg::test::TempDir old("legacy_probe");
    const auto keep = old.path() / ".nxrpg-check-123456/fs-ja_dir/keep";
    nxrpg::test::write_bytes(keep, "old");
    fs::create_directory(old.path() / "games");
    auto safe = ZipInstallService(old.path()).check_storage();
    NXRPG_CHECK(safe.skipped_unicode && safe.rows.size() == 4 && safe.executed_ok() && !safe.passed());
    NXRPG_CHECK(fs::file_size(keep) == 3);
    for (auto& row : safe.rows) if (row.key == "long") row.native = "TooLongPath";
    NXRPG_CHECK(safe.basic_ok() && !safe.executed_ok());
  }
#ifdef NXRPG_TEST_FILE_FAILURES
  {
    nxrpg::test::TempDir card("unicode_fallback");
    const auto dir = card.path() / "games";
    fs::create_directory(dir);
    ZipInstallService service(card.path());
    write_zip(dir / "Probe.zip", {{"js/rmmz_core.js", "mz"}, {"img/確認.png", "full payload"}});
    probe_failure = 2;  // Created, then lost on open. Never publish under the unsafe name.
    NXRPG_CHECK(service.start("Probe.zip") && finish(service) == Result::Installed);
    const auto result = service.status().installed;
    NXRPG_CHECK(!probe_failure && result && result->folder.starts_with("g_"));
    NXRPG_CHECK(fs::exists(dir / "Probe.zip") && !fs::exists(dir / "Probe"));
    if (result) {
      const auto alias = dir / result->folder / ".nxrpg-data/f0.png";
      NXRPG_CHECK(fs::file_size(alias) == 12);
      ZipInstallService restarted(card.path());
      const auto safe = restarted.check_storage();
      NXRPG_CHECK(safe.skipped_unicode && safe.rows.size() == 4 && safe.mapped_games == 1 && safe.basic_ok());
      fs::remove(alias);
      const auto broken = restarted.check_storage();
      NXRPG_CHECK(broken.invalid_maps == 1 && broken.mapped_games == 0 && broken.skipped_unicode);
    }
    write_zip(dir / "XP.zip", {{"Data/Scripts.rxdata", "xp"}, {"图.png", "asset"}});
    NXRPG_CHECK(service.start("XP.zip") && finish(service) == Result::Installed);
    NXRPG_CHECK(service.status().installed && !fs::exists(dir / "XP"));
    write_zip(dir / "VX.zip", {{"Data/Scripts.rvdata", "vx"}, {"图.png", "asset"}});
    NXRPG_CHECK(service.start("VX.zip") && finish(service) == Result::Installed);
    NXRPG_CHECK(service.status().installed && service.status().installed->folder.starts_with("g_"));
  }
  {
    nxrpg::test::TempDir card("lost_entry");
    const auto dir = card.path() / "games";
    fs::create_directory(dir);
    ZipInstallService service(card.path());
    write_zip(dir / "A.zip", {{"js/rpg_core.js", "mv"}, {"img/かな.png", "png"}});
    hide_entry = true;
    NXRPG_CHECK(service.start("A.zip") && finish(service) == Result::Installed);
    NXRPG_CHECK(!hide_entry && service.status().installed && service.status().installed->folder.starts_with("g_"));
    NXRPG_CHECK(fs::exists(dir / "A.zip") && !fs::exists(dir / "A"));
    auto residuals = [&] {
      unsigned count = 0;
      for (const auto& entry : fs::directory_iterator(card.path()))
        if (entry.path().filename().string().starts_with(".nxp-")) ++count;
      return count;
    };
    NXRPG_CHECK(residuals() == 1);
    NXRPG_CHECK(ZipInstallService(card.path()).check_storage().skipped_unicode);
    NXRPG_CHECK(residuals() == 1);
  }
  {
    nxrpg::test::TempDir card("budget");
    const auto dir = card.path() / "games";
    fs::create_directory(dir);
    ZipInstallService service(card.path());
    for (size_t bytes : {262, 263}) {
      const auto folder = std::to_string(bytes);
      const auto leaf = std::string(bytes - (dir / folder).string().size() - 1, 'a');
      const auto file = folder + ".zip";
      write_zip(dir / file, {{"js/rpm.js", "x"}, {"js/rmmz_core.js", "mz"}, {leaf.c_str(), "data"}});
      NXRPG_CHECK(service.start(file) && finish(service) == Result::Installed);
      NXRPG_CHECK(service.status().installed && service.status().installed->folder.starts_with("g_") == (bytes == 263));
    }
  }
  fail_sync_at = 1;
  const auto partial_report = installer.check_storage();
  NXRPG_CHECK(!partial_report.passed() && partial_report.cleanup.empty());
  NXRPG_CHECK(partial_report.rows.size() == 11 && partial_report.rows.front().standard.starts_with("sync") &&
              partial_report.rows.back().standard.empty());
#endif
  NXRPG_CHECK(fs::file_size(root / ".nxrpg-check-existing/keep") == 3);
  for (const auto& item : fs::directory_iterator(root)) {
    const auto name = item.path().filename().string();
    NXRPG_CHECK(!name.starts_with(".nxrpg-check-") || name == ".nxrpg-check-existing");
  }

  auto install = [&](const std::string& name) {
    NXRPG_CHECK(installer.start(name, ZipInstallService::Mode::Normal));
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
    // CP936 hiragana, with and without a validated Unicode path override.
    for (const bool unicode : {false, true}) {
      const std::string raw = "www/audio/bgm/\xa4\xbd\xa4\xce.rpgmvo";
      const std::string chosen = "www/audio/bgm/その音.rpgmvo";
      const std::string file = unicode ? "Extra.zip" : "Gbk.zip";
      const auto archive = dir / file;
      write_zip(archive, {{"www/js/rpg_core.js", "// MV"}});
      const auto crc = crc32(0, reinterpret_cast<const Bytef*>(raw.data()), raw.size());
      std::string extra("up", 2);
      extra.push_back(static_cast<char>(5 + chosen.size()));
      extra.append("\0\1", 2);
      for (unsigned shift = 0; shift < 32; shift += 8) extra.push_back(static_cast<char>(crc >> shift));
      extra.append(chosen);
      auto zip = zipOpen64(archive.string().c_str(), APPEND_STATUS_ADDINZIP);
      NXRPG_CHECK(zip != nullptr);
      NXRPG_CHECK(zipOpenNewFileInZip64(zip, raw.c_str(), nullptr, nullptr, 0,
          unicode ? extra.data() : nullptr, unicode ? extra.size() : 0, nullptr, 0, 0, 0) == ZIP_OK);
      NXRPG_CHECK(zipWriteInFileInZip(zip, "sound", 5) == ZIP_OK);
      NXRPG_CHECK(zipCloseFileInZip(zip) == ZIP_OK && zipClose(zip, nullptr) == ZIP_OK);
      NXRPG_CHECK(legacy.start(file) && finish(legacy) == Result::Installed);
      const auto target = dir / archive.stem() / (unicode ? chosen : "www/audio/bgm/その.rpgmvo");
      std::ifstream input(target, std::ios::binary);
      NXRPG_CHECK(input && std::string(std::istreambuf_iterator<char>(input), {}) == "sound");
      NXRPG_CHECK(!fs::exists(target.parent_path() / ".nxrpg-write"));
    }
    nxrpg::test::TempDir separate("zip_install_wrapped");
    const auto wrapped_games = separate.path() / "games";
    fs::create_directory(wrapped_games);
    // No directory records, mixed-language wrapper and nested resource paths.
    write_zip(wrapped_games / "().zip", {{"テスト(内层)/Game.ini", "[Game]\nLibrary=RGSS301.dll\nTitle=Test\n"},
                                 {"テスト(内层)/Data/Scripts.rvdata2", "scripts"},
                                 {"テスト(内层)/Graphics/人物/立绘.png", "png"}});
    ZipInstallService direct(separate.path());
    NXRPG_CHECK(direct.start("().zip", ZipInstallService::Mode::Normal));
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

  {
    nxrpg::test::TempDir recovery("zip_cleanup");
    const auto dir = recovery.path() / "games";
    fs::create_directory(dir);
    write_zip(dir / "Partial.zip", {{"nested/blocked.bin", "failed"}});
    write_zip(dir / "Other.zip", {{"skip", "keep"}});
    ZipInstallService service(recovery.path());
    fail_cleanup = true;
    NXRPG_CHECK(service.start("Partial.zip") && finish(service) == Result::IoError);
    fail_cleanup = false;
    NXRPG_CHECK(service.status().cleanup_error.find("blocked.bin") != std::string::npos);
    NXRPG_CHECK(fs::file_size(dir / "Partial/.nxrpg-incomplete") > 0);
    NXRPG_CHECK(fs::exists(dir / "Partial.zip") && fs::exists(dir / "Other.zip"));
    const auto token = service.archives().back().retry_token;
    NXRPG_CHECK(!token.empty());
    NXRPG_CHECK(service.start("Partial.zip", ZipInstallService::Mode::Retry, token + "x"));
    NXRPG_CHECK(finish(service) == Result::DestinationExists && fs::exists(dir / "Partial/nested/blocked.bin"));
    nxrpg::test::write_bytes(dir / "Partial/player.txt", "keep");
    NXRPG_CHECK(service.start("Partial.zip", ZipInstallService::Mode::Retry, token));
    NXRPG_CHECK(finish(service) == Result::IoError && fs::exists(dir / "Partial/player.txt"));
    NXRPG_CHECK(fs::exists(dir / "Partial/nested/blocked.bin"));
    fs::remove(dir / "Partial/player.txt");
    NXRPG_CHECK(service.start("Partial.zip", ZipInstallService::Mode::Retry, token));
    NXRPG_CHECK(finish(service) == Result::UnsupportedGame && !fs::exists(dir / "Partial"));
    NXRPG_CHECK(fs::exists(dir / "Partial.zip") && fs::exists(dir / "Other.zip"));
  }
  {
    nxrpg::test::TempDir card("zip_retry");
    const auto dir = card.path() / "games";
    fs::create_directory(dir);
    write_zip(dir / "Retry.zip", {{"blocked.bin", "abc"}, {"js/rpg_core.js", "// MV"}});
    ZipInstallService retry(card.path());
    fail_after_create = true;
    NXRPG_CHECK(retry.start("Retry.zip") && finish(retry) == Result::IoError);
    NXRPG_CHECK(!fail_after_create && !fs::exists(dir / "Retry") && fs::exists(dir / "Retry.zip"));
    fail_after_create = fail_cleanup = true;
    NXRPG_CHECK(retry.start("Retry.zip") && finish(retry) == Result::IoError);
    fail_cleanup = false;
    NXRPG_CHECK(retry.status().file == "blocked.bin");
    NXRPG_CHECK(retry.status().primary_error.find("errno=") != std::string::npos);
    NXRPG_CHECK(retry.status().cleanup_error.find("blocked.bin") != std::string::npos);
    const auto token = retry.archives().at(0).retry_token;
    NXRPG_CHECK(!token.empty());
    auto stamp = fs::last_write_time(dir / "Retry.zip");
    fs::last_write_time(dir / "Retry.zip", stamp + 10s);
    NXRPG_CHECK(retry.start("Retry.zip", ZipInstallService::Mode::Retry, token));
    NXRPG_CHECK(finish(retry) == Result::DestinationExists && fs::exists(dir / "Retry/blocked.bin"));
    fs::last_write_time(dir / "Retry.zip", stamp);
    fs::create_directory_symlink(dir, dir / "Retry/link");
    NXRPG_CHECK(retry.start("Retry.zip", ZipInstallService::Mode::Retry, token));
    NXRPG_CHECK(finish(retry) == Result::IoError && fs::exists(dir / "Retry.zip"));
    fs::remove(dir / "Retry/link");
    NXRPG_CHECK(retry.start("Retry.zip", ZipInstallService::Mode::Retry, token));
    NXRPG_CHECK(finish(retry) == Result::Installed && fs::exists(dir / "Retry/js/rpg_core.js"));
    NXRPG_CHECK(fs::exists(dir / "Retry.zip") && !fs::exists(dir / "Retry/.nxrpg-incomplete"));
    NXRPG_CHECK(retry.start("Retry.zip", ZipInstallService::Mode::Retry, token));
    NXRPG_CHECK(finish(retry) == Result::DestinationExists);
    NXRPG_CHECK(!retry.available_folder("..") && !retry.available_folder("Retry") && !retry.available_folder("a/b"));
    NXRPG_CHECK(retry.start("Retry.zip", ZipInstallService::Mode::Separate, {}, "別のゲーム"));
    NXRPG_CHECK(finish(retry) == Result::Installed && fs::exists(dir / "別のゲーム/js/rpg_core.js"));
    NXRPG_CHECK(fs::exists(dir / "Retry/js/rpg_core.js") && fs::exists(dir / "Retry.zip"));
  }
  write_zip(games / "Kept.zip", {{"js/rpg_core.js", "// MV"},
      {"data/System.json", R"({"gameTitle":"Published before cleanup"})"}});
  block_archive_removal.store(true);
  const auto revision = installer.status().library_revision;
  NXRPG_CHECK(installer.start("Kept.zip") && finish(installer) == Result::Installed);
  block_archive_removal.store(false);
  const auto published = installer.status();
  NXRPG_CHECK(!published.source_removed && published.library_revision == revision + 1 &&
              published.installed && published.installed->title == "Published before cleanup");
  const auto retained = restarted.archives();
  const auto kept = std::ranges::find(retained, "Kept.zip", &ZipInstallService::Archive::name);
  NXRPG_CHECK(kept != retained.end() && kept->installed == published.installed && !kept->pending());
  NXRPG_CHECK(restarted.remove_installed_archive("Kept.zip"));
  NXRPG_CHECK(!fs::exists(games / "Kept.zip") && fs::is_regular_file(games / "Published before cleanup/js/rpg_core.js"));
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
  {
    nxrpg::test::TempDir legacy("zip_legacy");
    const auto dir = legacy.path() / "games";
    nxrpg::test::write_bytes(dir / "Legacy/unknown.bin", "keep");
    write_zip(dir / "Legacy.zip", {{"www/js/rpg_core.js", "// MV"}});
    ZipInstallService retry(legacy.path());
    NXRPG_CHECK(retry.archives().at(0).separate_folder == "Legacy (2)");
    NXRPG_CHECK(retry.start("Legacy.zip", ZipInstallService::Mode::Normal) && finish(retry) == Result::DestinationExists);
    NXRPG_CHECK(retry.start("Legacy.zip", ZipInstallService::Mode::Separate) && finish(retry) == Result::Installed);
    NXRPG_CHECK(fs::is_regular_file(dir / "Legacy (2)/www/js/rpg_core.js"));
    NXRPG_CHECK(fs::file_size(dir / "Legacy/unknown.bin") == 4 && fs::exists(dir / "Legacy.zip"));
    NXRPG_CHECK(retry.start("Legacy.zip", ZipInstallService::Mode::Separate) && finish(retry) == Result::DestinationExists);
    nxrpg::test::write_bytes(dir / "Legacy/js/rpg_core.js", "// MV");
    NXRPG_CHECK(retry.archives().at(0).existing_game);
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
    NXRPG_CHECK(fs::file_size(games / "Cancel" / nxrpg::EngineDetector::install_marker) > 0);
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
