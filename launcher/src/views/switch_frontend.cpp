#include "launcher/views/lvgl_home.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

#include <switch.h>

#include "launcher/services/core_dispatcher.hpp"
#include "launcher/services/home_shortcut.h"
#include "launcher/views/full_memory_guide.hpp"
#include "lvgl.h"
#include "nxrpg/logger.hpp"
#include "nxrpg/paths.hpp"

static_assert(nxrpg::paths::kLauncherNro == NXRPG_SHORTCUT_LAUNCHER_PATH);

namespace nxrpg::launcher::views {
namespace {

std::uint32_t now_ms() {
  return static_cast<std::uint32_t>(armTicksToNs(armGetSystemTick()) / 1000000ULL);
}

// LVGL draws into libnx's linear buffer and presents the last dirty region of each frame.
class HomeDisplay {
 public:
  bool open() {
    Result rc = framebufferCreate(&framebuffer_, nwindowGetDefault(), kHomeWidth, kHomeHeight,
                                  PIXEL_FORMAT_BGRA_8888, 2);
    if (R_SUCCEEDED(rc)) rc = framebufferMakeLinear(&framebuffer_);
    if (R_FAILED(rc)) {
      NXLOG_ERROR("home", "framebuffer setup failed: 0x%x", static_cast<unsigned>(rc));
      return false;
    }
    lv_init();
    initialized_ = true;
    lv_tick_set_cb(now_ms);
    display_ = lv_display_create(kHomeWidth, kHomeHeight);
    if (!display_) return false;
    lv_display_set_user_data(display_, this);
    lv_display_set_color_format(display_, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers_with_stride(display_, framebuffer_.buf_linear, nullptr,
                                       framebuffer_.stride * kHomeHeight, framebuffer_.stride,
                                       LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(display_, flush);

    touch_device_ = lv_indev_create();
    if (!touch_device_) return false;
    lv_indev_set_user_data(touch_device_, this);
    lv_indev_set_display(touch_device_, display_);
    lv_indev_set_type(touch_device_, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(touch_device_, read_touch);
    appletHook(&hook_, on_applet, this);
    hooked_ = true;
    return true;
  }

  ~HomeDisplay() {
    if (hooked_) appletUnhook(&hook_);
    if (touch_device_) lv_indev_delete(touch_device_);
    if (display_) lv_display_delete(display_);
    if (initialized_) lv_deinit();
    if (framebuffer_.has_init) framebufferClose(&framebuffer_);
  }

  lv_obj_t* screen() const { return lv_display_get_screen_active(display_); }

  void require_release() {
    await_release_ = true;
    touching_ = false;
    lv_indev_reset(touch_device_, nullptr);
  }

  u64 read_input(PadState& pad) {
    if (std::exchange(reset_input_, false)) {
      require_release();
      lv_obj_invalidate(screen());
    }
    padUpdate(&pad);
    HidTouchScreenState touch{};
    const bool touching = hidGetTouchScreenStates(&touch, 1) && touch.count > 0;
    const auto buttons = padGetButtons(&pad);
    if (appletGetFocusState() != AppletFocusState_InFocus) {
      if (!await_release_) require_release();
      return 0;
    }
    if (await_release_) {
      await_release_ = buttons != 0 || touching;
      return 0;
    }
    touching_ = touching;
    if (touching) {
      point_ = {static_cast<int32_t>(touch.touches[0].x), static_cast<int32_t>(touch.touches[0].y)};
    }
    return buttons;
  }

 private:
  static void on_applet(AppletHookType type, void* arg) {
    if (type == AppletHookType_OnFocusState || type == AppletHookType_OnResume ||
        type == AppletHookType_OnOperationMode) {
      static_cast<HomeDisplay*>(arg)->reset_input_ = true;
    }
  }

  static void flush(lv_display_t* display, const lv_area_t*, uint8_t*) {
    if (lv_display_flush_is_last(display)) {
      auto& fb = static_cast<HomeDisplay*>(lv_display_get_user_data(display))->framebuffer_;
      framebufferBegin(&fb, nullptr);
      framebufferEnd(&fb);
    }
    lv_display_flush_ready(display);
  }

  static void read_touch(lv_indev_t* device, lv_indev_data_t* data) {
    const auto& self = *static_cast<HomeDisplay*>(lv_indev_get_user_data(device));
    data->state = self.touching_ ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    data->point = self.point_;
  }

  Framebuffer framebuffer_{};
  AppletHookCookie hook_{};
  lv_display_t* display_ = nullptr;
  lv_indev_t* touch_device_ = nullptr;
  lv_point_t point_{};
  bool initialized_ = false;
  bool hooked_ = false;
  bool await_release_ = true;
  bool touching_ = false;
  bool reset_input_ = false;
};

void fit_font_lines(lv_font_t* font, int size) {
  constexpr std::array<uint32_t, 8> probes = {'A', 0xC1, 'd', 'g', 'j', 'p', 0x590F, 0xAC00};
  int top = 0;
  int bottom = 0;
  for (auto cp : probes) {
    lv_font_glyph_dsc_t glyph{};
    if (lv_font_get_glyph_dsc(font, &glyph, cp, 0) && glyph.resolved_font == font && glyph.box_h) {
      top = std::max(top, glyph.ofs_y + glyph.box_h);
      bottom = std::min(bottom, static_cast<int>(glyph.ofs_y));
    }
  }
  if (top == 0) return;
  const int padding = size / 8;
  font->line_height = top - bottom + 2 * padding;
  font->base_line = -bottom + padding;
}

class HomeFonts {
 public:
  explicit HomeFonts(std::string_view language) {
    auto zh = PlSharedFontType_ChineseSimplified;
    auto zh_extra = PlSharedFontType_ChineseTraditional;
    if (language == "zh-TW") std::swap(zh, zh_extra);
    for (auto type : {PlSharedFontType_Standard, zh, zh_extra, PlSharedFontType_KO}) {
      PlFontData data{};
      if (R_SUCCEEDED(plGetSharedFontByType(&data, type))) sources_.push_back(data);
    }
    if (sources_.empty()) NXLOG_WARN("home", "system fonts unavailable");
  }

  ~HomeFonts() {
    for (auto* font : fonts_) lv_tiny_ttf_destroy(font);
  }

  LvglHome::Fonts create() { return {chain(18), chain(24), chain(36)}; }

 private:
  const lv_font_t* chain(int size) {
    lv_font_t* first = nullptr;
    lv_font_t* last = nullptr;
    int ascent = 0;
    int descent = 0;
    for (const auto& source : sources_) {
      auto* font = lv_tiny_ttf_create_data_ex(source.address, source.size, size, LV_FONT_KERNING_NORMAL, 160);
      if (!font) continue;
      fonts_.push_back(font);
      fit_font_lines(font, size);
      ascent = std::max(ascent, font->line_height - font->base_line);
      descent = std::max(descent, static_cast<int>(font->base_line));
      if (last) last->fallback = font;
      else first = font;
      last = font;
    }
    if (!first) return &lv_font_montserrat_14;
    first->line_height = ascent + descent;
    first->base_line = descent;
    last->fallback = &lv_font_montserrat_14;
    return first;
  }

  std::vector<PlFontData> sources_;
  std::vector<lv_font_t*> fonts_;
};

class ControllerInput {
 public:
  void update(auto& view, u64 buttons, std::uint32_t now) {
    const auto pressed = buttons & ~std::exchange(previous_, buttons);
    constexpr std::array actions = {
        std::pair<u64, HomeKey>{HidNpadButton_A, HomeKey::Confirm},
        std::pair<u64, HomeKey>{HidNpadButton_B, HomeKey::Back},
        std::pair<u64, HomeKey>{HidNpadButton_X, HomeKey::Refresh},
        std::pair<u64, HomeKey>{HidNpadButton_Y, HomeKey::GameSettings},
        std::pair<u64, HomeKey>{HidNpadButton_Plus, HomeKey::Settings},
        std::pair<u64, HomeKey>{HidNpadButton_Minus, HomeKey::Favorite},
        std::pair<u64, HomeKey>{HidNpadButton_L, HomeKey::PreviousTab},
        std::pair<u64, HomeKey>{HidNpadButton_R, HomeKey::NextTab},
        std::pair<u64, HomeKey>{HidNpadButton_ZL, HomeKey::PreviousEngine},
        std::pair<u64, HomeKey>{HidNpadButton_ZR, HomeKey::NextEngine},
    };
    for (const auto& [mask, key] : actions) {
      if (pressed & mask) {
        view.press(key);
        return;
      }
    }
    constexpr std::array directions = {
        std::pair<u64, HomeKey>{HidNpadButton_AnyUp, HomeKey::Up},
        std::pair<u64, HomeKey>{HidNpadButton_AnyDown, HomeKey::Down},
        std::pair<u64, HomeKey>{HidNpadButton_AnyLeft, HomeKey::Left},
        std::pair<u64, HomeKey>{HidNpadButton_AnyRight, HomeKey::Right},
    };
    for (const auto& [mask, key] : directions) {
      if (!(buttons & mask)) continue;
      const bool new_direction = direction_ != mask;
      if (new_direction || now - repeated_at_ >= repeat_delay_) {
        direction_ = mask;
        repeated_at_ = now;
        repeat_delay_ = new_direction ? 280 : 85;
        view.press(key);
      }
      return;
    }
    direction_ = 0;
  }

 private:
  u64 previous_ = 0;
  u64 direction_ = 0;
  std::uint32_t repeated_at_ = 0;
  std::uint32_t repeat_delay_ = 0;
};

void edit_text(LvglHome& home, const I18nService& i18n, const std::string& query, HomeAction action) {
  SwkbdConfig keyboard{};
  const Result rc = swkbdCreate(&keyboard, 0);
  if (R_FAILED(rc)) {
    NXLOG_WARN("home", "swkbdCreate failed: 0x%x", static_cast<unsigned>(rc));
    home.show_notice(i18n.translate("home.keyboard_failed"));
    return;
  }
  swkbdConfigMakePresetDefault(&keyboard);
  swkbdConfigSetType(&keyboard, SwkbdType_All);
  swkbdConfigSetDicFlag(&keyboard, 1);
  swkbdConfigSetHeaderText(&keyboard, i18n.translate(action == HomeAction::InstallFolder ? "zip.rename" :
      action == HomeAction::Rename ? "home.rename" : "library.search_keyword").c_str());
  swkbdConfigSetStringLenMax(&keyboard, 63);
  swkbdConfigSetInitialText(&keyboard, query.c_str());
  char text[256]{};
  const Result shown = swkbdShow(&keyboard, text, sizeof(text));
  swkbdClose(&keyboard);
  if (R_FAILED(shown)) return;
  if (action == HomeAction::InstallFolder) home.set_install_folder(text);
  else if (action == HomeAction::Rename) home.set_display_title(text);
  else home.set_query(text);
}

std::string_view system_guide_language() {
  SetLanguage language = SetLanguage_ENUS;
  if (R_SUCCEEDED(setInitialize())) {
    u64 code = 0;
    if (R_SUCCEEDED(setGetSystemLanguage(&code))) (void)setMakeLanguage(code, &language);
    setExit();
  }
  switch (language) {
    case SetLanguage_ZHCN:
    case SetLanguage_ZHTW:
    case SetLanguage_ZHHANS:
    case SetLanguage_ZHHANT: return "zh-CN";
    default: return "en-US";
  }
}

std::string create_home_shortcut(const I18nService& i18n) {
  const auto result = nxrpg_install_home_shortcut();
  std::string_view message = "shortcut.failed";
  switch (result.status) {
    case NxShortcut_Created: message = "shortcut.created"; break;
    case NxShortcut_TargetMissing: message = "shortcut.target_missing"; break;
    case NxShortcut_Conflict: message = "shortcut.conflict"; break;
    case NxShortcut_Unavailable: message = "shortcut.unavailable"; break;
    case NxShortcut_CleanupIncomplete: message = "shortcut.cleanup_incomplete"; break;
    case NxShortcut_Failed: break;
  }
  if (result.status != NxShortcut_Created) {
    NXLOG_WARN("shortcut", "%s: status=%d result=0x%x", result.stage, result.status,
               static_cast<unsigned>(result.code));
  }
  auto text = i18n.translate(message);
  if (result.code) {
    char code[16]{};
    std::snprintf(code, sizeof code, "0x%08x", static_cast<unsigned>(result.code));
    text += "\n";
    text += code;
  }
  return text;
}

void initialize_input(PadState& pad) {
  padConfigureInput(1, HidNpadStyleSet_NpadStandard);
  padInitializeDefault(&pad);
  hidInitializeTouchScreen();
}

void pace_frame(std::uint32_t start) {
  const auto elapsed = now_ms() - start;
  if (elapsed < 16) svcSleepThread((16 - elapsed) * 1000000ULL);
}

}  // namespace

int run_switch_full_memory_guide() {
  HomeDisplay display;
  if (!display.open()) return 1;

  auto language = system_guide_language();
  HomeFonts fonts(language);
  const auto faces = fonts.create();
  lv_font_glyph_dsc_t glyph{};
  if (language == "zh-CN" && !lv_font_get_glyph_dsc(faces.body, &glyph, 0x5168, 0)) language = "en-US";
  I18nService i18n;
  (void)i18n.load_from_directory("romfs:/nxrpg_i18n", language);
  FullMemoryGuide guide(display.screen(), faces, i18n);
  PadState pad{};
  initialize_input(pad);
  ControllerInput input;
  while (appletMainLoop()) {
    const auto start = now_ms();
    input.update(guide, display.read_input(pad), start);
    lv_timer_handler();
    if (guide.exit_requested()) break;
    if (guide.take_shortcut_request()) {
      guide.show_result(create_home_shortcut(i18n));
      display.require_release();
    }
    pace_frame(start);
  }
  return 0;
}

int run_switch_frontend(const BootContext& ctx, I18nService& i18n, const std::filesystem::path& locale_dir,
                        HomeState state) {
  HomeDisplay display;
  if (!display.open()) {
    NXLOG_ERROR("home", "LVGL initialization failed");
    return 1;
  }
  HomeFonts fonts(i18n.active_language());
  TransferService transfer;
  ZipInstallService installer(ctx.sd_path());
  PadState pad{};
  initialize_input(pad);
  LvglHome home(display.screen(), fonts.create(), ctx, i18n, locale_dir, transfer, installer, state);
  ControllerInput input;
  NXLOG_INFO("home", "LVGL launcher ready (from_core=%d)", ctx.returned_from_core);
  while (appletMainLoop()) {
    const auto start = now_ms();
    input.update(home, display.read_input(pad), start);
    lv_timer_handler();
    if (auto request = home.update()) {
      switch (request->action) {
        case HomeAction::Keyboard:
          edit_text(home, i18n, state.search_query, request->action);
          display.require_release();
          break;
        case HomeAction::Rename:
        case HomeAction::InstallFolder:
          edit_text(home, i18n, request->initial_text, request->action);
          display.require_release();
          break;
        case HomeAction::Launch:
          if (CoreDispatcher::dispatch(*request->game, ctx.sd_path(), true)) return 0;
          home.show_notice(i18n.translate("precheck.dispatch_failed"));
          break;
        case HomeAction::CreateHomeShortcut:
          home.show_notice(create_home_shortcut(i18n));
          display.require_release();
          break;
        case HomeAction::Quit: return 0;
      }
    }
    pace_frame(start);
  }
  return 0;
}

}  // namespace nxrpg::launcher::views
