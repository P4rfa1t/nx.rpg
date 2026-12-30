#include "launcher/views/full_memory_guide.hpp"
#include "launcher/views/lvgl_home.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string_view>
#include <thread>
#include <vector>

#include <minizip/zip.h>

#include "launcher/services/config_service.hpp"
#include "launcher/services/core_dispatcher.hpp"
#include "launcher/services/library_service.hpp"
#include "launcher/services/zip_install_service.hpp"
#include "lvgl.h"
#include "test_common.hpp"

using namespace nxrpg;
using namespace nxrpg::launcher;
using namespace nxrpg::launcher::views;

namespace {

lv_obj_t* find_label(lv_obj_t* obj, std::string_view text, bool button_only = false) {
  if (lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) return nullptr;
  if (lv_obj_has_class(obj, &lv_label_class) && lv_label_get_text(obj) == text &&
      (!button_only || lv_obj_is_clickable(lv_obj_get_parent(obj)))) return obj;
  for (uint32_t i = lv_obj_get_child_count(obj); i > 0; --i) {
    if (auto* child = find_label(lv_obj_get_child(obj, i - 1), text, button_only)) return child;
  }
  return nullptr;
}

void write_zip(const std::filesystem::path& path, std::string_view contents) {
  zipFile zip = zipOpen64(path.string().c_str(), APPEND_STATUS_CREATE);
  NXRPG_CHECK(zip != nullptr);
  if (!zip) return;
  NXRPG_CHECK(zipOpenNewFileInZip64(zip, "www/js/rpg_core.js", nullptr, nullptr, 0, nullptr, 0,
      nullptr, Z_DEFLATED, Z_BEST_SPEED, 0) == ZIP_OK);
  NXRPG_CHECK(zipWriteInFileInZip(zip, contents.data(), static_cast<unsigned>(contents.size())) == ZIP_OK);
  NXRPG_CHECK(zipCloseFileInZip(zip) == ZIP_OK);
  NXRPG_CHECK(zipOpenNewFileInZip64(zip, "www/data/System.json", nullptr, nullptr, 0, nullptr, 0,
      nullptr, Z_DEFLATED, Z_BEST_SPEED, 0) == ZIP_OK);
  constexpr std::string_view manifest = R"({"gameTitle":"Zipped MV"})";
  NXRPG_CHECK(zipWriteInFileInZip(zip, manifest.data(), static_cast<unsigned>(manifest.size())) == ZIP_OK);
  NXRPG_CHECK(zipCloseFileInZip(zip) == ZIP_OK);
  NXRPG_CHECK(zipOpenNewFileInZip64(zip, "www/index.html", nullptr, nullptr, 0, nullptr, 0,
      nullptr, Z_DEFLATED, Z_BEST_SPEED, 0) == ZIP_OK);
  constexpr std::string_view html = R"(<script src="js/rpg_core.js"></script>)";
  NXRPG_CHECK(zipWriteInFileInZip(zip, html.data(), static_cast<unsigned>(html.size())) == ZIP_OK);
  NXRPG_CHECK(zipCloseFileInZip(zip) == ZIP_OK);
  NXRPG_CHECK(zipClose(zip, nullptr) == ZIP_OK);
}

class Framebuffer {
 public:
  Framebuffer() : pixels_(kHomeWidth * kHomeHeight) {
    lv_init();
    display_ = lv_display_create(kHomeWidth, kHomeHeight);
    lv_display_set_buffers(display_, pixels_.data(), nullptr, pixels_.size() * sizeof(uint32_t),
                           LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(display_, [](lv_display_t* disp, const lv_area_t*, uint8_t*) {
      lv_display_flush_ready(disp);
    });
    input_ = lv_indev_create();
    lv_indev_set_type(input_, LV_INDEV_TYPE_POINTER);
    lv_indev_set_user_data(input_, this);
    lv_indev_set_read_cb(input_, [](lv_indev_t* device, lv_indev_data_t* data) {
      const auto& self = *static_cast<Framebuffer*>(lv_indev_get_user_data(device));
      data->point = self.point_;
      data->state = self.state_;
    });
  }

  ~Framebuffer() {
    lv_indev_delete(input_);
    lv_display_delete(display_);
    lv_deinit();
  }

  lv_obj_t* screen() const { return lv_display_get_screen_active(display_); }
  lv_obj_t* find(std::string_view text) const { return find_label(screen(), text); }

  bool tap_label(std::string_view name) {
    auto* title = find_label(screen(), name, true);
    NXRPG_CHECK_MSG(title, name);
    if (!title) return false;
    lv_refr_now(display_);
    lv_area_t area{};
    lv_obj_get_coords(title, &area);
    point_ = {(area.x1 + area.x2) / 2, (area.y1 + area.y2) / 2};
    state_ = LV_INDEV_STATE_PRESSED;
    lv_indev_read(input_);
    state_ = LV_INDEV_STATE_RELEASED;
    lv_indev_read(input_);
    return true;
  }

  std::optional<HomeRequest> tap(LvglHome& home, std::string_view name) {
    return tap_label(name) ? home.update() : std::nullopt;
  }

  bool drew_frame() {
    lv_refr_now(display_);
    return pixels_[0] != 0 && std::ranges::any_of(pixels_, [this](auto color) { return color != pixels_[0]; });
  }

 private:
  std::vector<uint32_t> pixels_;
  lv_display_t* display_;
  lv_indev_t* input_;
  lv_point_t point_{};
  lv_indev_state_t state_ = LV_INDEV_STATE_RELEASED;
};

constexpr LvglHome::Fonts kFonts{&lv_font_montserrat_14, &lv_font_montserrat_14, &lv_font_montserrat_14};

}  // namespace

int main() {
  test::TempDir sandbox("lvgl_home");
  BootContext ctx;
  ctx.sd_root = sandbox.path().generic_string();
  I18nService i18n;
  NXRPG_CHECK(i18n.load_from_directory(NXRPG_I18N_DIR, "en-US"));
  TransferService transfer;
  ZipInstallService installer(ctx.sd_root);
  Framebuffer fb;
  {
    FullMemoryGuide guide(fb.screen(), kFonts, i18n);
    NXRPG_CHECK(fb.drew_frame());
    NXRPG_CHECK(fb.find("Full-memory mode required") && fb.find(i18n.translate("startup.hold_r")));
    NXRPG_CHECK(fb.find(i18n.translate("startup.ban_notice")) && !fb.find("Game Library"));
    for (auto key : {HomeKey::Down, HomeKey::Refresh, HomeKey::GameSettings, HomeKey::Settings,
                     HomeKey::Favorite, HomeKey::NextTab}) guide.press(key);
    NXRPG_CHECK(!guide.exit_requested());
    guide.press(HomeKey::Confirm);
    NXRPG_CHECK(guide.exit_requested());
  }
  {
    FullMemoryGuide guide(fb.screen(), kFonts, i18n);
    const auto create = i18n.translate("shortcut.create");
    const auto confirm = i18n.translate("shortcut.confirm");
    NXRPG_CHECK(!fb.find("R") && fb.find(create) && !fb.find(confirm));
    guide.press(HomeKey::Up);
    guide.press(HomeKey::Confirm);
    NXRPG_CHECK(fb.find(confirm) && !guide.take_shortcut_request());
    guide.press(HomeKey::Confirm);  // Cancel is the default, not Create.
    NXRPG_CHECK(!fb.find(confirm) && !guide.exit_requested() && !guide.take_shortcut_request());
    NXRPG_CHECK(fb.tap_label(create) && fb.find(confirm));
    guide.press(HomeKey::Right);
    guide.press(HomeKey::Back);
    NXRPG_CHECK(!guide.take_shortcut_request());
    NXRPG_CHECK(fb.tap_label(create) && fb.tap_label(create));
    NXRPG_CHECK(guide.take_shortcut_request() && !guide.take_shortcut_request());
    guide.press(HomeKey::Confirm);
    NXRPG_CHECK(!guide.take_shortcut_request());
    guide.show_result(i18n.translate("shortcut.unavailable"));
    NXRPG_CHECK(fb.find(i18n.translate("shortcut.unavailable")));
    guide.press(HomeKey::Back);
    guide.press(HomeKey::Up);
    guide.press(HomeKey::Confirm);
    guide.press(HomeKey::Right);
    guide.press(HomeKey::Confirm);
    NXRPG_CHECK(guide.take_shortcut_request() && !guide.exit_requested());
    guide.show_result(i18n.translate("shortcut.created"));
    NXRPG_CHECK(fb.find(i18n.translate("shortcut.created")));
    guide.press(HomeKey::Confirm);
    NXRPG_CHECK(fb.tap_label("Exit nx.rpg") && guide.exit_requested());
  }
  {
    const I18nService missing_translations;
    FullMemoryGuide guide(fb.screen(), kFonts, missing_translations);
    NXRPG_CHECK(fb.find("Full-memory mode required") && fb.find("Ban risk"));
    guide.press(HomeKey::Back);
    NXRPG_CHECK(guide.exit_requested());
  }
  {
    I18nService chinese;
    NXRPG_CHECK(chinese.load_from_directory(NXRPG_I18N_DIR, "zh-CN"));
    FullMemoryGuide guide(fb.screen(), kFonts, chinese);
    NXRPG_CHECK(fb.find("请以全内存模式启动") && fb.find("封禁风险"));
  }
  {
    auto returned = ctx;
    returned.returned_from_core = true;
    HomeState state;
    const auto fatal = i18n.translate("app.last_run_fatal");
    state.message = fatal;
    LvglHome home(fb.screen(), kFonts, returned, i18n, NXRPG_I18N_DIR, transfer, installer, state);
    NXRPG_CHECK(fb.find(fatal) && !fb.find("Full-memory mode required"));
    home.press(HomeKey::Back);
    NXRPG_CHECK(state.page == HomePage::Library && !fb.find(fatal));
  }
  {
    HomeState state;
    LvglHome home(fb.screen(), kFonts, ctx, i18n, NXRPG_I18N_DIR, transfer, installer, state);
    NXRPG_CHECK(fb.drew_frame());
    NXRPG_CHECK(fb.find("Your library is empty") && !fb.find("Album Mode"));
    home.press(HomeKey::Confirm);
    NXRPG_CHECK(!home.update());
    NXRPG_CHECK(state.page == HomePage::Import);
    NXRPG_CHECK(fb.find((sandbox.path() / "games").generic_string() + "/"));
    NXRPG_CHECK(fb.find("Start USB MTP") && fb.find("Start Wi-Fi FTP"));
    NXRPG_CHECK(!fb.find("Archives to install (1)"));
    NXRPG_CHECK(!fb.tap(home, "Start USB MTP"));
    NXRPG_CHECK(fb.find("Could not start transfer\n\nAvailable on Nintendo Switch only"));
    home.press(HomeKey::Back);
    NXRPG_CHECK(!home.update() && state.page == HomePage::Import);
  }

  const auto mv = sandbox.path() / "games/Amber";
  test::write_bytes(mv / "index.html", "<script src=main.js></script>");
  test::write_bytes(mv / "js/rpg_core.js", "// synthetic MV marker");
  test::write_bytes(mv / "data/System.json", R"({"gameTitle":"Amber MV","title1Name":"Title"})");
  for (int i = 1; i <= 8; ++i) {
    const std::string name = "Voyage " + std::to_string(i);
    const auto game = sandbox.path() / "games" / name;
    test::write_bytes(game / "Game.ini", "[Game]\nLibrary=RGSS301.dll\nTitle=" + name + "\n");
    test::write_bytes(game / "Data/Scripts.rvdata2", "synthetic Ace marker");
  }
  test::write_bytes(sandbox.path() / "cores/jsc-mvz.nro", "default core existence probe");
  test::write_bytes(sandbox.path() / "cores/nxjs-mvz.nro", "core existence probe");
  {
    HomeState state;
    LvglHome home(fb.screen(), kFonts, ctx, i18n, NXRPG_I18N_DIR, transfer, installer, state);
    NXRPG_CHECK(fb.find("Amber MV") && fb.find("MV") && fb.find("VX Ace"));
    NXRPG_CHECK(fb.drew_frame());
    auto* full = find_label(fb.screen(), "Voyage 1", true);
    NXRPG_CHECK(full && lv_obj_get_width(lv_obj_get_parent(full)) > 1100);
    for (int i = 0; i < 8; ++i) home.press(HomeKey::Down);
    NXRPG_CHECK(fb.find("Voyage 8") && fb.find("2 / 2"));
    NXRPG_CHECK(!fb.tap(home, "Previous") && fb.find("1 / 2"));
    NXRPG_CHECK(!fb.tap(home, "Next") && fb.find("2 / 2"));
    NXRPG_CHECK(!fb.tap(home, "Voyage 8"));
    NXRPG_CHECK(state.selected_id == EngineDetector::compute_game_id("Voyage 8"));
    home.press(HomeKey::Settings);
    NXRPG_CHECK(state.page == HomePage::Settings && fb.find("Global Settings"));
    NXRPG_CHECK(!fb.tap(home, "Environment & Logs"));
    NXRPG_CHECK(!fb.tap(home, "Test SD card paths"));
    const auto check_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!fb.find(i18n.translate("diagnostics.sd_ok")) && std::chrono::steady_clock::now() < check_deadline) {
      (void)home.update();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    for (const auto* key : {"sd_basic", "sd_unicode", "sd_mapping", "sd_no_map"})
      NXRPG_CHECK(fb.find(i18n.translate(std::string("diagnostics.") + key)));
    NXRPG_CHECK(fb.find(i18n.translate("diagnostics.sd_ascii")) && fb.find(i18n.translate("diagnostics.sd_mixed")));
    NXRPG_CHECK(fb.find(i18n.translate("diagnostics.sd_na")) && fb.find(i18n.translate("diagnostics.sd_ok")));
    home.press(HomeKey::Back);
    NXRPG_CHECK(fb.find("cores/nxjs-mvz.nro") && fb.find("Present") && fb.find("Missing"));
    NXRPG_CHECK(!fb.tap(home, i18n.translate("settings.general")));
    NXRPG_CHECK(!fb.tap(home, "HOME Menu Shortcut"));
    NXRPG_CHECK(fb.find("Create an nx.rpg shortcut?"));
    NXRPG_CHECK(fb.find(i18n.translate("shortcut.target") + "\nsdmc:/switch/nx.rpg/nx.rpg.nro\n\n" +
                        i18n.translate("startup.ban_notice")));
    // The default confirmation target is Cancel; opening the prompt never installs.
    home.press(HomeKey::Confirm);
    NXRPG_CHECK(!home.update() && !fb.find("Create an nx.rpg shortcut?"));
    NXRPG_CHECK(!fb.tap(home, "HOME Menu Shortcut"));
    const auto shortcut = fb.tap(home, "Create Shortcut");
    NXRPG_CHECK(shortcut && shortcut->action == HomeAction::CreateHomeShortcut && !shortcut->game);
    NXRPG_CHECK(!home.update() && state.page == HomePage::Settings);
    NXRPG_CHECK(!fb.tap(home, "Show FPS Overlay"));
    NXRPG_CHECK(ConfigService::load_global(ctx.sd_root).video.show_fps);
    NXRPG_CHECK(!fb.tap(home, "UI Language"));
    NXRPG_CHECK(!fb.tap(home, "简体中文"));
    NXRPG_CHECK(i18n.active_language() == "zh-CN" && fb.find("全局设置"));
    NXRPG_CHECK(!fb.tap(home, "界面语言"));
    NXRPG_CHECK(!fb.tap(home, "English"));
    NXRPG_CHECK(ConfigService::load_global(ctx.sd_root).ui_language == "en-US");
    NXRPG_CHECK(!fb.tap(home, "Game controller"));
    NXRPG_CHECK(!fb.tap(home, "Return to launcher chord"));
    NXRPG_CHECK(!fb.tap(home, "L"));
    NXRPG_CHECK(!fb.tap(home, "R"));
    home.press(HomeKey::Refresh);
    NXRPG_CHECK(fb.find("Select at least two different buttons."));
    NXRPG_CHECK(ConfigService::load_global(ctx.sd_root).input.exit_combo.size() == 3);
    home.press(HomeKey::Back);
    NXRPG_CHECK(!fb.tap(home, "A"));
    home.press(HomeKey::Refresh);
    NXRPG_CHECK((ConfigService::load_global(ctx.sd_root).input.exit_combo == std::vector<std::string>{"PLUS", "A"}));
    home.press(HomeKey::Back);
    NXRPG_CHECK(state.page == HomePage::Library && state.selected_id == EngineDetector::compute_game_id("Voyage 8"));

    home.press(HomeKey::NextTab);
    NXRPG_CHECK(state.page == HomePage::Search);
    home.press(HomeKey::Confirm);
    const auto keyboard = home.update();
    NXRPG_CHECK(keyboard && keyboard->action == HomeAction::Keyboard);
    home.set_query("amBER");
    NXRPG_CHECK(fb.find("Amber MV") && !fb.find("Voyage 8"));
    NXRPG_CHECK(!fb.tap(home, "Clear Filters"));
    NXRPG_CHECK(state.search_query.empty() && fb.find("Enter game title"));
    home.press(HomeKey::Refresh);
    const auto edit = home.update();
    NXRPG_CHECK(edit && edit->action == HomeAction::Keyboard);
    home.set_query("amber");
    const auto id = EngineDetector::compute_game_id("Amber");
    NXRPG_CHECK(!fb.tap(home, "-  Favorite"));
    NXRPG_CHECK(state.page == HomePage::Search && state.search_selected_id == id && fb.find("-  Unfavorite"));

    home.press(HomeKey::GameSettings);
    NXRPG_CHECK(state.page == HomePage::GameDetails && fb.find("Isolated Save Path  (0 files)"));
    NXRPG_CHECK(fb.find("Remove from Favorites"));
    const auto report_label = i18n.translate("report.title");
    const auto recheck_label = "X  " + i18n.translate("report.recheck");
    NXRPG_CHECK(!fb.tap(home, report_label));
    NXRPG_CHECK(fb.find(recheck_label) && fb.drew_frame());
    NXRPG_CHECK(!fb.tap(home, recheck_label));
    NXRPG_CHECK(fb.find(recheck_label));
    home.press(HomeKey::Refresh);
    NXRPG_CHECK(fb.find(recheck_label));
    home.press(HomeKey::Back);
    NXRPG_CHECK(fb.find(report_label) && !fb.find(recheck_label));
    NXRPG_CHECK(!fb.tap(home, "Display & Performance"));
    NXRPG_CHECK(!fb.tap(home, "CPU Clock Profile"));
    NXRPG_CHECK(!fb.tap(home, "Follow System"));
    NXRPG_CHECK(ConfigService::load_per_game(ctx.sd_root, id).cpu_profile == "system_default");
    NXRPG_CHECK(!fb.tap(home, "CPU Clock Profile"));
    NXRPG_CHECK(!fb.tap(home, "Inherit Global (Follow System)"));
    NXRPG_CHECK(ConfigService::load_per_game(ctx.sd_root, id).cpu_profile == "inherit");
    NXRPG_CHECK(!fb.tap(home, "Aspect Scaling Mode"));
    NXRPG_CHECK(!fb.tap(home, "Stretch"));
    NXRPG_CHECK(ConfigService::load_per_game(ctx.sd_root, id).scaling_mode == ScalingMode::Stretch);
    NXRPG_CHECK(!fb.tap(home, "Aspect Scaling Mode"));
    NXRPG_CHECK(!fb.tap(home, "Inherit Global (Fit)"));
    NXRPG_CHECK(!ConfigService::load_per_game(ctx.sd_root, id).scaling_mode);
    NXRPG_CHECK(!fb.tap(home, "Game controller"));
    NXRPG_CHECK(!fb.tap(home, "Game menu"));
    NXRPG_CHECK(!fb.tap(home, "ZR"));
    NXRPG_CHECK(ConfigService::load_per_game(ctx.sd_root, id).controller.menu == "ZR");
    NXRPG_CHECK(!fb.tap(home, "Game menu"));
    NXRPG_CHECK(!fb.tap(home, "Inherit Global (X)"));
    NXRPG_CHECK(!ConfigService::load_per_game(ctx.sd_root, id).controller.menu);
    NXRPG_CHECK(!fb.tap(home, "Return to launcher chord"));
    NXRPG_CHECK(!fb.tap(home, "ZR"));
    home.press(HomeKey::Refresh);
    NXRPG_CHECK(ConfigService::load_per_game(ctx.sd_root, id).controller.exit_combo.has_value());
    NXRPG_CHECK(!fb.tap(home, "Return to launcher chord"));
    home.press(HomeKey::GameSettings);
    NXRPG_CHECK(!ConfigService::load_per_game(ctx.sd_root, id).controller.exit_combo);
    NXRPG_CHECK(!fb.tap(home, "Compatibility"));
    NXRPG_CHECK(!fb.tap(home, "MV Renderer"));
    NXRPG_CHECK(!fb.tap(home, "Canvas2D"));
    NXRPG_CHECK(ConfigService::load_per_game(ctx.sd_root, id).mvz_renderer == "canvas2d");
    home.press(HomeKey::Back);
    NXRPG_CHECK(state.page == HomePage::Search && state.search_query == "amber" && state.search_selected_id == id);

    NXRPG_CHECK(!fb.tap(home, "Amber MV"));
    auto start = fb.tap(home, "A  Launch Game");
    NXRPG_CHECK(start && start->action == HomeAction::Launch && start->game && start->game->title == "Amber MV");
    if (start && start->game) NXRPG_CHECK(CoreDispatcher::dispatch(*start->game, ctx.sd_root, false));
    NXRPG_CHECK(std::filesystem::is_regular_file(sandbox.path() / "runtime/launch.json"));
    NXRPG_CHECK(state.page == HomePage::Search);
    home.press(HomeKey::PreviousTab);
    NXRPG_CHECK(!fb.tap(home, "Recent") && !fb.find("Amber MV"));
    NXRPG_CHECK(!fb.tap(home, "All Games") && fb.find("Voyage 8"));
    home.press(HomeKey::Down);
    home.press(HomeKey::Confirm);
    NXRPG_CHECK(fb.find(i18n.translate("precheck.missing_core") + "\n\nMissing core NRO: " +
                        (sandbox.path() / "cores/mkxp-z.nro").generic_string()));
    home.press(HomeKey::Back);
    home.press(HomeKey::Favorite);
    NXRPG_CHECK(state.page == HomePage::Library && fb.find("-  Unfavorite"));
    NXRPG_CHECK(!fb.tap(home, "Favorites") && fb.find("Amber MV") && fb.find("Voyage 8"));
    home.press(HomeKey::Favorite);
    NXRPG_CHECK(fb.find("Amber MV") && !fb.find("Voyage 8") && state.selected_id == id);
    NXRPG_CHECK(!fb.tap(home, "-  Unfavorite"));
    NXRPG_CHECK(!fb.find("Amber MV") && fb.find(i18n.translate("home.no_favorites")));
    home.press(HomeKey::Confirm);
    NXRPG_CHECK(!home.update() && state.collection == HomeCollection::Favorites);
    for (const auto& row : LibraryService(ctx.sd_root).load_cached_entries()) {
      NXRPG_CHECK(!row.favorite);
    }
  }

  // A display title survives reload/rescan without changing the original name or game ID.
  const auto amber_id = EngineDetector::compute_game_id("Amber");
  {
    HomeState state;
    state.selected_id = amber_id;
    LvglHome home(fb.screen(), kFonts, ctx, i18n, NXRPG_I18N_DIR, transfer, installer, state);
    home.press(HomeKey::GameSettings);
    const auto rename = fb.tap(home, "Custom game name");
    NXRPG_CHECK(rename && rename->action == HomeAction::Rename && rename->initial_text == "Amber MV");
    home.set_display_title("  琥珀港  ");
    NXRPG_CHECK(fb.find("琥珀港") && fb.find("Amber MV"));
    NXRPG_CHECK(ConfigService::load_per_game(ctx.sd_path(), amber_id).display_title == "琥珀港");
  }
  {
    HomeState state;
    state.selected_id = amber_id;
    LvglHome home(fb.screen(), kFonts, ctx, i18n, NXRPG_I18N_DIR, transfer, installer, state);
    home.press(HomeKey::Refresh);
    NXRPG_CHECK(fb.find("琥珀港") && state.selected_id == amber_id);
    home.press(HomeKey::NextTab);
    home.set_query("Amber");
    NXRPG_CHECK(fb.find("琥珀港"));
    home.set_query("琥珀");
    NXRPG_CHECK(fb.find("琥珀港") && state.search_selected_id == amber_id);
    home.press(HomeKey::GameSettings);
    auto rename = fb.tap(home, "Custom game name");
    NXRPG_CHECK(rename && rename->initial_text == "琥珀港");
    NXRPG_CHECK(!fb.tap(home, "Restore name"));
    NXRPG_CHECK(fb.find("Amber MV") && !fb.find("琥珀港"));
    NXRPG_CHECK(ConfigService::load_per_game(ctx.sd_path(), amber_id).display_title.empty());
  }

  // Only exercise uninstall inside the disposable test SD tree.
  {
    namespace fs = std::filesystem;
    const auto game = sandbox.path() / "games/Group/Temporary";
    test::write_bytes(game / "www/js/rpg_core.js", "// MV");
    test::write_bytes(game / "www/data/System.json", R"({"gameTitle":"Temporary"})");
    const auto id = EngineDetector::compute_game_id("Group/Temporary");
    const auto save = sandbox.path() / "saves" / id / "file1.rpgsave";
    test::write_bytes(save, "keep this");
    const auto stamp = fs::last_write_time(game);
    LibraryService library(ctx.sd_path());
    auto candidate = *EngineDetector::inspect_directory(game);
    candidate.id = "wrong";
    NXRPG_CHECK(!library.delete_game(candidate, stamp));
    candidate.id = id;
    NXRPG_CHECK(!library.delete_game(candidate, stamp - std::chrono::seconds(5)));
    auto invalid = candidate;
    invalid.game_path = (sandbox.path() / "games").generic_string();
    NXRPG_CHECK(!library.delete_game(invalid, stamp));
    invalid.game_path = (sandbox.path() / "games/../saves" / id).generic_string();
    NXRPG_CHECK(!library.delete_game(invalid, stamp));
    NXRPG_CHECK(fs::exists(save) && fs::exists(game));
    HomeState state;
    state.selected_id = id;
    LvglHome home(fb.screen(), kFonts, ctx, i18n, NXRPG_I18N_DIR, transfer, installer, state);
    home.press(HomeKey::GameSettings);
    NXRPG_CHECK(fb.find(game.generic_string()));
    home.set_display_title("My test game");
    NXRPG_CHECK(!fb.tap(home, "Delete game") && fb.find("Delete this game?"));
    home.press(HomeKey::Confirm);
    NXRPG_CHECK(!home.update() && fs::exists(game) && !fb.find("Delete this game?"));
    NXRPG_CHECK(!fb.tap(home, "Delete game"));
    NXRPG_CHECK(!fb.tap(home, "Delete permanently"));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!fb.find(i18n.translate("home.deleted")) && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      (void)home.update();
    }
    NXRPG_CHECK(fb.find(i18n.translate("home.deleted")) && !fs::exists(game));
    NXRPG_CHECK(fs::exists(game.parent_path()) && fs::exists(mv) && fs::exists(save));
    NXRPG_CHECK(ConfigService::load_per_game(ctx.sd_path(), id).display_title == "My test game");
    home.press(HomeKey::Back);
    NXRPG_CHECK(state.page == HomePage::Library && state.selected_id != id && !fb.find("My test game"));
  }

  auto wait_title = [&](LvglHome& home) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (fb.find(i18n.translate("zip.read_title")) && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
      (void)home.update();
    }
    NXRPG_CHECK(fb.find("Install this archive?"));
  };
  // --- ZIP discovery → install → view in library, driven through the home UI ---
  {
    HomeState state;
    state.page = HomePage::Archives;
    LvglHome home(fb.screen(), kFonts, ctx, i18n, NXRPG_I18N_DIR, transfer, installer, state);
    write_zip(sandbox.path() / "games/Packaged.zip", "// synthetic MV archive");
    home.press(HomeKey::Refresh);
    home.press(HomeKey::Confirm);
    wait_title(home);
    NXRPG_CHECK(state.page == HomePage::Archives && fb.find("Zipped MV"));
    home.press(HomeKey::Back);
  }
  ZipInstallService::Status install_status;
  {
    HomeState state;
    LvglHome home(fb.screen(), kFonts, ctx, i18n, NXRPG_I18N_DIR, transfer, installer, state);
    NXRPG_CHECK(fb.find("Archives to install (1)"));  // pending banner, hidden when none
    const auto archives = fb.tap(home, "Archives to install (1)");
    NXRPG_CHECK(!archives);  // banner tap opens the pending list directly
    NXRPG_CHECK(state.page == HomePage::Archives);
    NXRPG_CHECK(fb.find("Packaged.zip"));
    // The archive row already has focus, so one tap opens the confirm dialog.
    const auto confirm = fb.tap(home, "Packaged.zip");
    NXRPG_CHECK(!confirm);
    wait_title(home);
    NXRPG_CHECK(fb.find("Zipped MV") && fb.find(i18n.translate("zip.cleanup_after_install")));
    home.press(HomeKey::Back);
    NXRPG_CHECK(installer.status().result == ZipInstallService::Result::Idle);
    NXRPG_CHECK(std::filesystem::is_regular_file(sandbox.path() / "games/Packaged.zip"));
    NXRPG_CHECK(!fb.tap(home, "Packaged.zip"));
    wait_title(home);
    home.press(HomeKey::Up);
    home.press(HomeKey::Confirm);
    const auto edit = home.update();
    NXRPG_CHECK(edit && edit->action == HomeAction::InstallFolder && edit->initial_text == "Zipped MV");
    home.set_install_folder("Packaged");
    NXRPG_CHECK(fb.find("Packaged"));
    const auto start = fb.tap(home, "Install");
    NXRPG_CHECK(!start);  // installation starts in the background
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (installer.status().result == ZipInstallService::Result::Installing &&
           std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
      (void)home.update();  // drives poll_services / progress bar
    }
    install_status = installer.status();
    NXRPG_CHECK(install_status.result == ZipInstallService::Result::Installed);
    NXRPG_CHECK(install_status.installed && install_status.installed->title == "Packaged");
    // The home loop polls on a 300 ms cadence; keep feeding it until the
    // archives page re-renders into the installed state.
    const auto settled = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!fb.find("View in Game Library") && std::chrono::steady_clock::now() < settled) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      (void)home.update();
    }
    NXRPG_CHECK(fb.find("View in Game Library") && fb.find("Source archive deleted."));
    NXRPG_CHECK(install_status.source_removed && !fb.find("Packaged.zip"));
    // The archives page now offers to jump straight into the library.
    const auto view = fb.tap(home, "View in Game Library");
    NXRPG_CHECK(!view);
    NXRPG_CHECK(state.page == HomePage::Library);
    NXRPG_CHECK(install_status.installed && state.selected_id == install_status.installed->id);
    NXRPG_CHECK(fb.find("Packaged"));
    NXRPG_CHECK(!fb.find("Archives to install (1)"));
    NXRPG_CHECK(!std::filesystem::exists(sandbox.path() / "games/Packaged.zip"));
    NXRPG_CHECK(std::filesystem::is_regular_file(sandbox.path() / "games/Packaged/www/js/rpg_core.js"));
    // Launch the freshly installed game from its library row.
    home.press(HomeKey::Confirm);
    auto start_launch = home.update();
    NXRPG_CHECK(start_launch && start_launch->action == HomeAction::Launch &&
                start_launch->game && start_launch->game->title == "Zipped MV");
    if (start_launch && start_launch->game) {
      NXRPG_CHECK(CoreDispatcher::dispatch(*start_launch->game, ctx.sd_root, false));
      NXRPG_CHECK(ConfigService::load_global(ctx.sd_root).library.last_selected_game_id == state.selected_id);
    }
    const auto save = sandbox.path() / "saves" / state.selected_id / "file1.rpgsave";
    test::write_bytes(save, "existing save");
    write_zip(sandbox.path() / "games/Packaged.zip", "// replacement MV archive");
    NXRPG_CHECK(!fb.tap(home, "Import Games") && !fb.tap(home, "Install Archives"));
    NXRPG_CHECK(fb.find("Game exists"));
    NXRPG_CHECK(!fb.tap(home, "Packaged.zip"));
    wait_title(home);
    NXRPG_CHECK(fb.find("Zipped MV") && fb.find("Install separately"));
    auto keyboard = fb.tap(home, "Change install folder");
    NXRPG_CHECK(keyboard && keyboard->action == HomeAction::InstallFolder && keyboard->initial_text == "Zipped MV");
    home.set_install_folder("../invalid");
    NXRPG_CHECK(fb.find(i18n.translate("zip.invalid_folder")));
    keyboard = fb.tap(home, "Change install folder");
    NXRPG_CHECK(keyboard && keyboard->action == HomeAction::InstallFolder);
    home.set_install_folder("Second Copy");
    NXRPG_CHECK(fb.find("Install separately"));
    home.press(HomeKey::Confirm);
    NXRPG_CHECK(!std::filesystem::exists(sandbox.path() / "games/Second Copy") && std::filesystem::exists(save));
    NXRPG_CHECK(!fb.find("Install this archive?") && !fb.find("Delete Source Archive"));
  }
  {
    const auto partial = sandbox.path() / "games/Packaged" / EngineDetector::install_marker;
    test::write_bytes(partial, "");
    HomeState state;
    state.page = HomePage::Archives;
    LvglHome home(fb.screen(), kFonts, ctx, i18n, NXRPG_I18N_DIR, transfer, installer, state);
    NXRPG_CHECK(fb.find("Incomplete"));
    NXRPG_CHECK(!fb.tap(home, "Packaged.zip"));
    wait_title(home);
    NXRPG_CHECK(fb.find("Install separately") && !fb.find("Delete Source Archive"));
    std::filesystem::remove(partial);
  }
  {
    // An existing invalid config stays in place when edited or remembering a launch.
    const auto id = EngineDetector::compute_game_id("Amber");
    const auto global_path = sandbox.path() / "config/global.json";
    const auto game_path = sandbox.path() / "config/games" / (id + ".json");
    test::write_bytes(global_path, "[]");
    test::write_bytes(game_path, "{");
    HomeState state;
    state.selected_id = id;
    LvglHome home(fb.screen(), kFonts, ctx, i18n, NXRPG_I18N_DIR, transfer, installer, state);
    home.press(HomeKey::Settings);
    NXRPG_CHECK(!fb.tap(home, "Show FPS Overlay"));
    NXRPG_CHECK(fb.find(i18n.translate("settings.read_global_failed")));
    NXRPG_CHECK(!ConfigService::update_last_selected_game(ctx.sd_root, id));
    NXRPG_CHECK(!ConfigService::save_global(ctx.sd_root, GlobalConfig{}));
    NXRPG_CHECK(std::filesystem::file_size(global_path) == 2);
    home.press(HomeKey::Back);
    home.press(HomeKey::Back);
    home.press(HomeKey::GameSettings);
    NXRPG_CHECK(!fb.tap(home, "Compatibility"));
    NXRPG_CHECK(!fb.tap(home, "Emulate NW.js Environment (MV/MZ)"));
    NXRPG_CHECK(fb.find(i18n.translate("settings.read_game_failed")));
    NXRPG_CHECK(!ConfigService::save_per_game(ctx.sd_root, id, PerGameConfig{}));
    NXRPG_CHECK(std::filesystem::file_size(game_path) == 1);
  }
  {
    test::TempDir card("lvgl_rgss_check");
    BootContext local;
    local.sd_root = card.path().generic_string();
    test::write_bytes(card.path() / "cores/mkxp-z.nro", "fixture");
    test::write_bytes(card.path() / "games/Test/Game.ini", "[Game]\nLibrary=RGSS301.dll\nTitle=Test\n");
    test::write_bytes(card.path() / "games/Test/Data/Scripts.rvdata2", "incomplete");
    ZipInstallService local_installer(local.sd_root);
    HomeState state;
    LvglHome home(fb.screen(), kFonts, local, i18n, NXRPG_I18N_DIR, transfer, local_installer, state);
    home.press(HomeKey::GameSettings);
    NXRPG_CHECK(!fb.tap(home, i18n.translate("report.title")));
    NXRPG_CHECK(fb.find(i18n.translate("report.unknown")));
    home.press(HomeKey::Back);
    auto start = fb.tap(home, i18n.translate("actions.launch"));
    NXRPG_CHECK(start && start->action == HomeAction::Launch);
  }
  {
    test::TempDir card("lvgl_report_states");
    BootContext local;
    local.sd_root = card.path().generic_string();
    const auto root = card.path() / "games/Story";
    test::write_bytes(card.path() / "cores/jsc-mvz.nro", "fixture");
    test::write_bytes(root / "index.html", "start");
    test::write_bytes(root / "js/rpg_core.js", "MV");
    test::write_bytes(root / "js/plugins.js", R"([{"name":"Missing","status":true}])");
    ZipInstallService service(local.sd_root);
    HomeState state;
    LvglHome home(fb.screen(), kFonts, local, i18n, NXRPG_I18N_DIR, transfer, service, state);
    home.press(HomeKey::Confirm);
    NXRPG_CHECK(fb.find(i18n.translate("report.blocked")));
    home.press(HomeKey::Confirm);
    NXRPG_CHECK(!home.update() && !fb.find(i18n.translate("report.blocked")));
    home.press(HomeKey::GameSettings);
    NXRPG_CHECK(!fb.tap(home, i18n.translate("report.title")) && fb.find(i18n.translate("report.blocked")));
    test::write_bytes(root / "js/plugins/Missing.js", "require('addon.node')");
    NXRPG_CHECK(!fb.tap(home, "X  " + i18n.translate("report.recheck")) && fb.find(i18n.translate("report.limited")));
    NXRPG_CHECK(!fb.find(i18n.translate("report.plugin")));
    NXRPG_CHECK(!fb.tap(home, i18n.translate("report.all")) && fb.find(i18n.translate("report.plugin")));
    NXRPG_CHECK(!fb.tap(home, i18n.translate("report.risks")) && !fb.find(i18n.translate("report.plugin")));
    test::write_bytes(root / "js/plugins/Missing.js", "require('fs')");
    home.press(HomeKey::Refresh);
    NXRPG_CHECK(fb.find(i18n.translate("report.clear")));
    home.press(HomeKey::Back);
    std::filesystem::remove(root / "js/plugins/Missing.js");
    NXRPG_CHECK(!fb.tap(home, i18n.translate("actions.launch")) && fb.find(i18n.translate("report.blocked")));
    auto start = fb.tap(home, i18n.translate("actions.continue_anyway"));
    NXRPG_CHECK(start && start->action == HomeAction::Launch);
  }
  return test::finish();
}
