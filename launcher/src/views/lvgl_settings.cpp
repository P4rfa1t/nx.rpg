#include "nxrpg/paths.hpp"
#include "nxrpg/logger.hpp"
#include "launcher/services/core_dispatcher.hpp"
#include "lvgl_home_screen.hpp"

#include <algorithm>
#include <filesystem>

#include "launcher/services/home_shortcut.h"
#include "launcher/services/environment_doctor.hpp"

namespace nxrpg::launcher::views {
namespace {

constexpr std::array kLanguages = {
    std::pair{"zh-CN", "简体中文"}, std::pair{"en-US", "English"}, std::pair{"zh-TW", "繁體中文"},
    std::pair{"ja-JP", "日本語"}, std::pair{"ko-KR", "한국어"},
};
constexpr std::array kCpuProfiles = {
    CpuProfile::SystemDefault, CpuProfile::Stock1020, CpuProfile::Boost1581, CpuProfile::Boost1785,
};
constexpr std::array kScales = {ScalingMode::Fit, ScalingMode::Stretch, ScalingMode::Native};
constexpr std::array kEncodings = {
    TextEncoding::Auto, TextEncoding::Utf8, TextEncoding::ShiftJis, TextEncoding::Gbk,
    TextEncoding::Big5, TextEncoding::Cp949, TextEncoding::Cp1252,
};
constexpr std::array<std::string_view, 3> kRenderers = {"auto", "canvas2d", "webgl2"};
constexpr std::array<std::string_view, 3> kMvzRuntimes = {"inherit", "nxjs-mvz", "jsc-mvz"};

template <typename Range, typename Value>
std::size_t index_of(const Range& range, const Value& value) {
  const auto found = std::ranges::find(range, value);
  return found == range.end() ? 0 : static_cast<std::size_t>(found - range.begin());
}

std::size_t count_save_files(const std::filesystem::path& path) {
  std::size_t count = 0;
  std::error_code ec;
  for (std::filesystem::recursive_directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec)) {
    if (it->is_regular_file(ec)) ++count;
  }
  return count;
}

std::string play_time(std::uint64_t seconds) {
  return std::to_string(seconds / 3600) + " h " + std::to_string(seconds % 3600 / 60) + " m " +
         std::to_string(seconds % 60) + " s";
}

}  // namespace

const LibraryEntry* LvglHome::Screen::detail_entry() const {
  if (state_.page != HomePage::GameDetails) return nullptr;
  const auto it = std::ranges::find_if(entries_, [this](const LibraryEntry& entry) { return entry.game.id == detail_id_; });
  return it == entries_.end() ? nullptr : &*it;
}

void LvglHome::Screen::open_details() {
  if (matches_.empty()) return;
  detail_id_ = entry(selection_).game.id;
  detail_return_ = state_.page;
  section_ = Section::Overview;
  global_ = ConfigService::load_global(ctx_.sd_path());
  game_config_ = ConfigService::load_per_game(ctx_.sd_path(), detail_id_);
  save_file_count_ = count_save_files(ctx_.sd_path() / "saves" / detail_id_);
  open_page(HomePage::GameDetails);
}

void LvglHome::Screen::draw_settings() {
  const bool per_game = state_.page == HomePage::GameDetails;
  const auto* detail = detail_entry();
  if (per_game && !detail) return;
  if (chord_) {
    draw_chord();
    return;
  }

  const int count = per_game ? 4 : 3;
  const int pitch = (kContentWidth + 8) / count;
  int x = kMargin;
  auto section_button = [&](Section section, std::string_view name) {
    button({x, 104, pitch - 8, 52}, tr(name), {Kind::Section, static_cast<std::size_t>(section)},
           section == section_);
    x += pitch;
  };
  if (per_game) section_button(Section::Overview, "home.overview");
  section_button(Section::Display, per_game ? "settings.display_performance" : "settings.general");
  section_button(Section::Controls, "controller.title");
  if (per_game) section_button(Section::Compatibility, "settings.compatibility");
  else section_button(Section::Diagnostics, "tabs.diagnostics");

  if (section_ != Section::Overview) {
    const std::string title = detail ? detail->title() : tr(section_ == Section::Diagnostics ?
        "tabs.diagnostics" : section_ == Section::Controls ? "controller.title" : "tabs.settings");
    ellipsize(text(title, kMargin, 172, section_ == Section::Report ? 930 : kContentWidth, fonts_.heading), fonts_.heading->line_height);
  }
  switch (section_) {
    case Section::Report: draw_report(); break;
    case Section::Diagnostics: draw_diagnostics(); break;
    case Section::Overview: draw_overview(*detail); break;
    case Section::Display:
      if (per_game) draw_game_display();
      else draw_global_display();
      break;
    case Section::Controls: draw_controls(per_game); break;
    case Section::Compatibility: draw_compatibility(detail->game); break;
  }
}

void LvglHome::Screen::load_report(bool force) {
  if (const auto* item = detail_entry()) {
    report_ = CoreDispatcher::compatibility(item->game, ctx_.sd_path(), force);
    report_page_ = 0;
  }
}

void LvglHome::Screen::draw_report() {
  using C = Compatibility;
  auto color = [](C level) {
    if (level == C::Blocked) return lv_color_hex(0xa22b24);
    if (level == C::Limited) return lv_color_hex(0x885408);
    return level == C::Unknown ? kMuted : kAccent;
  };
  const auto state = report_.status == C::Clear ? "clear" : report_.status == C::Limited ? "limited" :
                     report_.status == C::Blocked ? "blocked" : "unknown";
  text(tr(std::string("report.") + state), kMargin, 234, 610, fonts_.body, color(report_.status));
  text(tr("report.time") + "  " + format_log_timestamp(report_.checked) + " UTC", 690, 239, 544, fonts_.small, kMuted);
  const auto important = static_cast<std::size_t>(std::count_if(report_.findings.begin(), report_.findings.end(),
      [](const Finding& f) { return f.level != C::Clear || f.reason == "reached"; }));
  const auto summary = report_.status == C::Clear ? std::min(kReportRows, report_.findings.size()) : important;
  const bool filter = summary < report_.findings.size();
  const auto visible = report_all_ ? report_.findings.size() : summary;
  const auto pages = std::max<std::size_t>(1, (visible + kReportRows - 1) / kReportRows);
  report_page_ = std::min(report_page_, pages - 1);
  for (std::size_t row = 0; row < kReportRows; ++row) {
    const auto pos = report_page_ * kReportRows + row;
    if (pos >= visible) break;
    const auto& item = report_.findings[pos];
    int y = 287 + static_cast<int>(row) * 54;
    block(root_, {kMargin, y, kContentWidth, 1}, kLine);
    auto* reason = text(tr("report." + item.reason), kMargin, y + 14, 422, fonts_.small, color(item.level));
    auto* evidence = text(item.evidence, 475, y + 12, 750, fonts_.body);
    for (auto* label : {reason, evidence}) {
      lv_obj_set_height(label, fonts_.body->line_height);
      lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_SCROLL);
    }
  }
  ellipsize(text(tr("report.hint"), kMargin, 567, kContentWidth, fonts_.small, kMuted), 53);
  if (filter) button({1000, 170, 230, 52}, tr(!report_all_ ? "report.all" : report_.status == C::Clear ? "report.summary" : "report.risks"), {Kind::ReportFilter});
  button({kMargin, 639, 226, 56}, "B  " + tr("home.overview"), {Kind::Section, static_cast<std::size_t>(Section::Overview)});
  button({294, 639, 292, 56}, "X  " + tr("report.recheck"), {Kind::Recheck});
  if (report_page_) button({664, 639, 190, 56}, tr("home.previous"), {Kind::ReportPage, report_page_ - 1});
  text(std::to_string(report_page_ + 1) + " / " + std::to_string(pages), 899, 651, 135, fonts_.body);
  if (report_page_ + 1 < pages) button({1046, 639, 190, 56}, tr("home.next"), {Kind::ReportPage, report_page_ + 1});
}

void LvglHome::Screen::draw_diagnostics() {
  // run_all_checks also cleans up temporary files. Keep this page read-only.
  const auto root = ctx_.sd_path();
  int x = kMargin;
  for (const char* name : {"easyrpg.nro", "mkxp-z.nro", "nxjs-mvz.nro", "jsc-mvz.nro"}) {
    std::error_code ec;
    const bool found = std::filesystem::is_regular_file(root / "cores" / name, ec);
    block(root_, {x, 237, 286, 115}, kPanel);
    ellipsize(text(std::string("cores/") + name, x + 16, 251, 254, fonts_.small), fonts_.small->line_height);
    block(root_, {x + 16, 310, 10, 10}, found ? kAccent : kMuted);
    text(tr(found ? "diagnostics.present" : "diagnostics.missing"), x + 36, 299, 236, fonts_.body,
         found ? kAccent : kMuted);
    x += 302;
  }
  const auto path = EnvironmentDoctor::most_recent_game_log(root / "logs/games").value_or(root / "runtime/last_run.log");
  const auto log = EnvironmentDoctor::inspect_last_run_log(path);
  text(tr("diagnostics.last_run"), kMargin, 393, 306, fonts_.body);
  ellipsize(text(paths::utf8(path), 360, 398, 876, fonts_.small, kMuted), 52);
  block(root_, {kMargin, 455, kContentWidth, 1}, kLine);
  const auto message = log.has_fatal ? log.fatal_line : tr(log.exists ? "diagnostics.no_fatal" : "diagnostics.no_log");
  ellipsize(text(message, kMargin, 478, kContentWidth, fonts_.body), 68);
  button({kMargin, 563, 464, 64}, tr("diagnostics.sd_check"), {Kind::StorageCheck});
}

void LvglHome::Screen::draw_overview(const LibraryEntry& entry) {
  const auto& game = entry.game;
  text(std::string("RPG Maker ") + engine_label(game.engine) + "   /   " + std::string(to_string(game.core)),
       kMargin, 176, kContentWidth, fonts_.small, kAccent);
  ellipsize(text(entry.title(), kMargin, 207, kContentWidth, fonts_.heading), 2 * fonts_.heading->line_height);
  text(tr("stats.play_time"), kMargin, 302, 246, fonts_.small, kMuted);
  text(play_time(entry.play_time_seconds), kMargin, 330, 246, fonts_.body);
  text(tr("settings.exec_name"), 314, 302, 315, fonts_.small, kMuted);
  ellipsize(text(game.exec_name, 314, 330, 315, fonts_.body), fonts_.body->line_height);
  if (!entry.display_title.empty()) {
    text(tr("home.original"), 660, 302, 550, fonts_.small, kMuted);
    ellipsize(text(entry.default_title(), 660, 330, 560, fonts_.body), fonts_.body->line_height);
    button({980, 382, 256, 56}, tr("home.restore_title"), {Kind::RestoreTitle});
  }
  button({kMargin, 382, 235, 56}, tr("actions.launch"), {Kind::Play}, false, true);
  button({295, 382, 315, 56}, tr(entry.favorite ? "home.remove_favorite" : "home.add_favorite"), {Kind::Favorite});
  button({642, 382, 316, 56}, tr("home.rename"), {Kind::Rename});
  block(root_, {kMargin, 461, kContentWidth, 1}, kLine);
  text(tr("home.game_path"), kMargin, 484, 285, fonts_.small, kMuted);
  auto* path = text(game.game_path, 340, 479, 656, fonts_.body);
  lv_label_set_long_mode(path, LV_LABEL_LONG_MODE_SCROLL);
  lv_obj_set_height(path, fonts_.body->line_height);
  auto* remove = button({1010, 472, 226, 54}, tr("home.delete_game"), {Kind::DeleteGame});
  lv_obj_set_style_text_color(lv_obj_get_child(remove, 0), lv_color_hex(0xa22b24), 0);
  text(tr("stats.save_dir") + "  (" + std::to_string(save_file_count_) + " " + tr("transfer.files") + ")",
       kMargin, 562, 290, fonts_.small, kMuted);
  const auto save = nxrpg::paths::utf8(ctx_.sd_path() / "saves" / game.id);
  ellipsize(text(save, 340, 557, 896, fonts_.body), 2 * fonts_.body->line_height);
}

void LvglHome::Screen::confirm_delete_game() {
  const auto* item = detail_entry();
  if (!item) return;
  auto busy = [this] { return transfer_.any_active() || installer_.status().result == ZipResult::Installing; };
  if (busy()) return notice(tr("home.delete_busy"));
  const auto& game = item->game;
  std::error_code ec;
  const auto stamp = std::filesystem::last_write_time(paths::from_utf8(game.game_path), ec);
  if (ec) return notice(tr("home.delete_failed"));
  show_dialog({tr("home.delete_confirm"), tr("home.delete_warning"), tr("home.delete_permanent"), [this, game, stamp, busy] {
    if (busy()) return notice(tr("home.delete_busy"));
    try {
      deletion_ = std::async(std::launch::async, [library = library_, game, stamp] {
        try { return library.delete_game(game, stamp); }
        catch (const std::exception&) { return false; }
      });
    } catch (const std::exception&) {
      return notice(tr("home.delete_failed"));
    }
    buttons_.clear();
    focused_.reset();
    lv_obj_set_clickable(block(root_, {0, 0, kHomeWidth, kHomeHeight}, kPaper), true);
    auto* message = text(tr("home.deleting"), kMargin, 330, kContentWidth, fonts_.heading);
    lv_obj_set_style_text_align(message, LV_TEXT_ALIGN_CENTER, 0);
  }, true});
}

void LvglHome::Screen::setting_row(std::string_view name, std::string_view value,
                                   std::function<void()> action) {
  const auto index = setting_actions_.size();
  setting_actions_.push_back(std::move(action));
  const int x = kMargin + static_cast<int>(index % 2) * 604;
  const int y = 232 + static_cast<int>(index / 2) * 102;
  const int width = index == 6 ? kContentWidth : 588;
  auto* tile = button({x, y, width, 90}, name, {Kind::Setting, index}, false, false, true);
  auto* caption = lv_obj_get_child(tile, 0);
  lv_obj_align(caption, LV_ALIGN_TOP_LEFT, 22, 10);
  auto* detail = label(tile, value, fonts_.small, kAccent);
  lv_obj_set_width(detail, width - 44);
  ellipsize(detail, fonts_.small->line_height);
  lv_obj_align(detail, LV_ALIGN_BOTTOM_LEFT, 22, -12);
}

void LvglHome::Screen::setting_choice(std::string_view key, std::vector<std::string> values,
                                      std::size_t selected, std::function<void(std::size_t)> choose) {
  const auto title = tr(key);
  const auto value = values[selected];
  setting_row(title, value, [this, title, values = std::move(values), selected, choose = std::move(choose)] {
    show_choices({title, values, selected, [this, choose](std::size_t index) {
      choose(index);
      if (!dialog_) render(current_focus());
    }});
  });
}

std::string LvglHome::Screen::switch_label(bool value) const {
  return tr(value ? "settings.on" : "settings.off");
}

std::string LvglHome::Screen::inherited(std::string value) const {
  return tr("settings.cpu_inherit") + " (" + value + ")";
}

bool LvglHome::Screen::save_global(const std::function<void(GlobalConfig&)>& change) {
  auto cfg = ConfigService::try_load_global(ctx_.sd_path());
  if (!cfg) {
    notice(tr("settings.read_global_failed"));
    return false;
  }
  change(*cfg);
  if (!ConfigService::save_global(ctx_.sd_path(), *cfg)) {
    notice(tr("settings.save_global_failed"));
    return false;
  }
  global_ = std::move(*cfg);
  return true;
}

bool LvglHome::Screen::save_game(const std::function<void(PerGameConfig&)>& change) {
  auto cfg = ConfigService::try_load_per_game(ctx_.sd_path(), detail_id_);
  if (!cfg) {
    notice(tr("settings.read_game_failed"));
    return false;
  }
  change(*cfg);
  if (!ConfigService::save_per_game(ctx_.sd_path(), detail_id_, *cfg)) {
    notice(tr("settings.save_failed"));
    return false;
  }
  game_config_ = std::move(*cfg);
  return true;
}

void LvglHome::Screen::set_display_title(std::string name) {
  const auto* item = detail_entry();
  if (!item || section_ != Section::Overview) return;
  const auto first = name.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) name.clear();
  else name = name.substr(first, name.find_last_not_of(" \t\r\n") - first + 1);
  if (name == item->default_title()) name.clear();
  if (name != game_config_.display_title && !save_game([&](PerGameConfig& cfg) { cfg.display_title = name; })) return;
  for (auto& row : entries_) if (row.game.id == detail_id_) row.display_title = name;
  render(Target{Kind::Rename});
}

void LvglHome::Screen::toggle_favorite() {
  const auto* visible = detail_entry();
  if (!visible && !matches_.empty()) visible = &entry(selection_);
  if (!visible) return;

  const auto& id = visible->game.id;
  bool favorite = false;
  if (!library_.toggle_favorite(id, &favorite)) {
    notice(tr("home.favorite_failed"));
    return;
  }
  for (auto& row : entries_) {
    if (row.game.id == id) row.favorite = favorite;
  }
  if (!favorite && state_.page == HomePage::Library && state_.collection == HomeCollection::Favorites) {
    const auto previous_row = selection_;
    rebuild_matches();
    if (matches_.empty()) {
      selected_id().clear();
      render(Target{Kind::Collection, static_cast<std::size_t>(HomeCollection::Favorites)});
    } else {
      selection_ = std::min(previous_row, matches_.size() - 1);
      render(Target{Kind::Game, selection_});
    }
  } else {
    render(current_focus());
  }
}

void LvglHome::Screen::change_language(std::string_view language) {
  if (i18n_.active_language() == language && global_.ui_language == language) return;
  I18nService loaded;
  if (!loaded.load_from_directory(locale_dir_, language) || loaded.active_language() != language) {
    notice(tr("settings.language_failed"));
    return;
  }
  if (save_global([language](GlobalConfig& c) { c.ui_language = language; })) i18n_ = std::move(loaded);
}

void LvglHome::Screen::draw_global_display() {
  std::vector<std::string> languages;
  std::vector<std::string_view> codes;
  for (const auto& [code, name] : kLanguages) {
    std::error_code ec;
    if (std::filesystem::is_regular_file(locale_dir_ / (std::string(code) + ".json"), ec)) {
      codes.emplace_back(code);
      languages.emplace_back(name);
    }
  }
  if (!codes.empty()) {
    const auto selected = index_of(codes, i18n_.active_language());
    setting_choice("settings.language", std::move(languages), selected,
                   [this, codes = std::move(codes)](std::size_t index) { change_language(codes[index]); });
  }
  setting_choice("settings.cpu_profile", {tr("settings.cpu_follow_system"), "1020 MHz", "1581 MHz", "1785 MHz"},
                 index_of(kCpuProfiles, global_.performance.default_cpu_profile), [this](std::size_t index) {
                   save_global([index](GlobalConfig& c) { c.performance.default_cpu_profile = kCpuProfiles[index]; });
                 });
  setting_choice("settings.scaling_mode", {tr("settings.scale_fit"), tr("settings.scale_stretch"), tr("settings.scale_native")},
                 index_of(kScales, global_.video.scaling_mode), [this](std::size_t index) {
                   save_global([index](GlobalConfig& c) { c.video.scaling_mode = kScales[index]; });
                 });
  auto toggle = [this](std::string_view key, bool value, auto member) {
    setting_row(tr(key), switch_label(value), [this, member] {
      if (save_global([member](GlobalConfig& c) { c.video.*member = !(c.video.*member); })) render(current_focus());
    });
  };
  toggle("settings.integer_scale", global_.video.integer_scale, &decltype(GlobalConfig::video)::integer_scale);
  toggle("settings.vsync", global_.video.vsync, &decltype(GlobalConfig::video)::vsync);
  toggle("settings.show_fps", global_.video.show_fps, &decltype(GlobalConfig::video)::show_fps);
  if (ctx_.memory_mode == MemoryExecutionMode::ApplicationFullRam) {
    setting_row(tr("shortcut.title"), tr("shortcut.create"), [this] { confirm_home_shortcut(); });
  }
}

void LvglHome::Screen::confirm_home_shortcut() {
  if (installer_.status().result == ZipResult::Installing) {
    notice(tr("zip.busy"));
    return;
  }
  if (transfer_.any_active()) {
    notice(tr("shortcut.stop_transfer"));
    return;
  }
  show_dialog({tr("shortcut.confirm"), tr("shortcut.target") + "\n" + NXRPG_SHORTCUT_LAUNCHER_PATH +
                   "\n\n" + tr("startup.ban_notice"), tr("shortcut.create"),
               [this] { request_ = {HomeAction::CreateHomeShortcut}; }});
}

void LvglHome::Screen::draw_game_display() {
  setting_choice("settings.default_encoding", {tr("settings.renderer_auto"), "UTF-8", "Shift JIS", "GBK", "Big5", "CP949", "CP1252"},
                 index_of(kEncodings, game_config_.encoding), [this](std::size_t index) {
                   save_game([index](PerGameConfig& c) { c.encoding = kEncodings[index]; });
                 });
  const auto cpu = parse_cpu_profile(game_config_.cpu_profile);
  const std::array<std::string, 4> cpus = {tr("settings.cpu_follow_system"), "1020 MHz", "1581 MHz", "1785 MHz"};
  setting_choice("settings.cpu_profile", {inherited(cpus[index_of(kCpuProfiles, global_.performance.default_cpu_profile)]),
                                          cpus[0], cpus[1], cpus[2], cpus[3]},
                 cpu ? index_of(kCpuProfiles, *cpu) + 1 : 0, [this](std::size_t index) {
                   save_game([index](PerGameConfig& c) { c.cpu_profile = index ? to_string(kCpuProfiles[index - 1]) : "inherit"; });
                 });
  const std::array<std::string, 3> scales = {tr("settings.scale_fit"), tr("settings.scale_stretch"), tr("settings.scale_native")};
  setting_choice("settings.scaling_mode", {inherited(scales[index_of(kScales, global_.video.scaling_mode)]),
                                           scales[0], scales[1], scales[2]},
                 game_config_.scaling_mode ? index_of(kScales, *game_config_.scaling_mode) + 1 : 0,
                 [this](std::size_t index) {
                   save_game([index](PerGameConfig& c) {
                     c.scaling_mode = index ? std::optional{kScales[index - 1]} : std::nullopt;
                   });
                 });
  game_override("settings.integer_scale", &PerGameConfig::integer_scale, global_.video.integer_scale);
  game_override("settings.vsync", &PerGameConfig::vsync, global_.video.vsync);
  game_override("settings.show_fps", &PerGameConfig::show_fps, global_.video.show_fps);
}

void LvglHome::Screen::game_toggle(std::string_view key, bool PerGameConfig::*member) {
  setting_row(tr(key), switch_label(game_config_.*member), [this, member] {
    if (save_game([member](PerGameConfig& c) { c.*member = !(c.*member); })) render(current_focus());
  });
}

void LvglHome::Screen::game_override(std::string_view key, std::optional<bool> PerGameConfig::*member, bool global) {
  const auto value = game_config_.*member;
  const std::size_t index = value ? (*value ? 1 : 2) : 0;
  setting_choice(key, {inherited(switch_label(global)), switch_label(true), switch_label(false)}, index,
                 [this, member](std::size_t next) {
                   save_game([member, next](PerGameConfig& c) {
                     c.*member = next ? std::optional{next == 1} : std::nullopt;
                   });
                 });
}

void LvglHome::Screen::draw_controls(bool per_game) {
  if (per_game) {
    game_override("settings.swap_confirm_cancel", &PerGameConfig::swap_confirm_cancel, global_.input.swap_confirm_cancel);
    game_override("settings.enable_touch", &PerGameConfig::enable_touch, global_.input.enable_touch);
  } else {
    auto toggle = [this](std::string_view key, bool value, auto member) {
      setting_row(tr(key), switch_label(value), [this, member] {
        if (save_global([member](GlobalConfig& c) { c.input.*member = !(c.input.*member); })) render(current_focus());
      });
    };
    toggle("settings.swap_confirm_cancel", global_.input.swap_confirm_cancel, &decltype(GlobalConfig::input)::swap_confirm_cancel);
    toggle("settings.enable_touch", global_.input.enable_touch, &decltype(GlobalConfig::input)::enable_touch);
  }

  for (const auto action : kControllerActions) {
    std::vector<std::string> options;
    for (const auto button : kControllerButtons) options.push_back(controller_button_name(button));
    const auto& global_button = global_.input.*action.binding;
    const auto& override = game_config_.controller.*action.override_field;
    std::size_t index = index_of(kControllerButtons, global_button);
    if (per_game) {
      index = override ? index_of(kControllerButtons, *override) + 1 : 0;
      options.insert(options.begin(), inherited(controller_button_name(global_button)));
    }
    setting_choice("controller." + std::string(action.key), std::move(options), index,
                   [this, action, per_game](std::size_t next) {
                     if (per_game) {
                       save_game([action, next](PerGameConfig& c) {
                         auto& binding = c.controller.*action.override_field;
                         if (next) binding = kControllerButtons[next - 1];
                         else binding.reset();
                       });
                     } else {
                       save_global([action, next](GlobalConfig& c) { c.input.*action.binding = kControllerButtons[next]; });
                     }
                   });
  }
  const auto& override = game_config_.controller.exit_combo;
  auto value = describe_chord(per_game && override ? *override : global_.input.exit_combo);
  setting_row(tr("controller.exitCombo"), per_game && !override ? inherited(value) : value,
              [this] { edit_chord(); });
}

void LvglHome::Screen::draw_compatibility(const DetectedGame& game) {
  switch (game.core) {
    case CoreKind::EasyRpg:
      game_toggle("settings.disable_rtp", &PerGameConfig::easyrpg_disable_rtp);
      break;
    case CoreKind::NxjsMvz:
    case CoreKind::JscMvz:
      setting_choice("settings.mvz_runtime", {tr("settings.runtime_default"), "nxjs-mvz", "jsc-mvz"},
                     index_of(kMvzRuntimes, game_config_.mvz_runtime), [this](std::size_t index) {
                       save_game([index](PerGameConfig& c) { c.mvz_runtime = kMvzRuntimes[index]; });
                     });
      game_toggle("settings.pretend_nwjs", &PerGameConfig::mvz_pretend_nwjs);
      if (game.engine == EngineKind::Rmmv) {
        setting_choice("settings.mv_renderer", {tr("settings.renderer_auto"), "Canvas2D", "WebGL2"},
                       index_of(kRenderers, game_config_.mvz_renderer), [this](std::size_t index) {
                         save_game([index](PerGameConfig& c) { c.mvz_renderer = kRenderers[index]; });
                       });
      }
      text(tr(game.engine == EngineKind::Rmmv ? "settings.mv_renderer_hint" : "settings.mz_renderer_hint"),
           kMargin, game.engine == EngineKind::Rmmv ? 452 : 370, kContentWidth, fonts_.body, kMuted);
      break;
    case CoreKind::MkxpZ:
      game_toggle("settings.win32_stubs", &PerGameConfig::mkxp_enable_win32_api_stubs);
      game_toggle("settings.solid_fonts", &PerGameConfig::mkxp_solid_fonts);
      game_toggle("settings.sub_image_fix", &PerGameConfig::mkxp_sub_image_fix);
      game_toggle("settings.frame_skip", &PerGameConfig::mkxp_frame_skip);
      break;
    case CoreKind::Unknown: break;
  }
}

std::string LvglHome::Screen::controller_button_name(std::string_view button) const {
  if (button == "PLUS") return "+";
  if (button == "MINUS") return "-";
  if (button == "LSTICK") return tr("controller.left_stick_click");
  if (button == "RSTICK") return tr("controller.right_stick_click");
  return std::string(button);
}

std::string LvglHome::Screen::describe_chord(const std::vector<std::string>& chord) const {
  std::string description;
  for (const auto& button : chord) {
    if (!description.empty()) description += " + ";
    description += button == "PLUS" ? "Plus" : button == "MINUS" ? "Minus" : controller_button_name(button);
  }
  return description;
}

void LvglHome::Screen::edit_chord() {
  chord_return_ = current_focus();
  chord_ = global_.input.exit_combo;
  if (state_.page == HomePage::GameDetails && game_config_.controller.exit_combo) chord_ = game_config_.controller.exit_combo;
  render(Target{Kind::ChordButton});
}

void LvglHome::Screen::draw_chord() {
  text(tr("controller.exitCombo"), kMargin, 132, 490, fonts_.heading);
  text(tr("controller.minButtons"), kMargin, 198, 490, fonts_.body, kMuted);
  ellipsize(text(describe_chord(*chord_), kMargin, 280, 490, fonts_.heading, kAccent), 175);
  button({kMargin, 486, 430, 60}, "X  " + tr("controller.save"), {Kind::SaveChord}, false, true);
  if (state_.page == HomePage::GameDetails)
    button({kMargin, 561, 430, 56}, "Y  " + tr("controller.inherit"), {Kind::InheritChord});

  // The face diamond and shoulder pairs follow the physical controller.
  auto* controller = block(root_, {548, 117, 688, 496}, kLine);
  lv_obj_set_style_radius(controller, 62, 0);
  // The D-pad navigates the editor; core chord bindings only accept the 12 named keys.
  const auto dpad = [&](int x, int y, HomeKey direction, const char* glyph) {
    auto* key = block(root_, {x, y, 74, 66}, kPanel);
    lv_obj_set_style_radius(key, 36, 0);
    lv_obj_set_style_bg_color(key, kSelectedFill, LV_STATE_PRESSED);
    lv_obj_set_clickable(key, true);
    lv_obj_center(label(key, glyph, fonts_.body, kText));
    lv_obj_set_user_data(key, this);
    lv_obj_add_event_cb(key, [](lv_event_t* event) {
      auto* obj = static_cast<lv_obj_t*>(lv_event_get_current_target(event));
      auto* screen = static_cast<Screen*>(lv_obj_get_user_data(obj));
      const auto key = static_cast<HomeKey>(reinterpret_cast<std::uintptr_t>(lv_event_get_user_data(event)));
      screen->press(key);
    }, LV_EVENT_CLICKED, reinterpret_cast<void*>(static_cast<std::uintptr_t>(direction)));
  };
  dpad(612, 440, HomeKey::Left, "←");
  dpad(770, 440, HomeKey::Right, "→");
  dpad(691, 371, HomeKey::Up, "↑");
  dpad(691, 509, HomeKey::Down, "↓");
  constexpr std::array<Rect, 12> positions{{
      {1140, 328, 74, 66}, {1061, 397, 74, 66}, {1061, 259, 74, 66}, {982, 328, 74, 66},
      {586, 200, 188, 48}, {1010, 200, 188, 48}, {586, 141, 188, 48}, {1010, 141, 188, 48},
      {897, 200, 74, 48}, {813, 200, 74, 48}, {588, 277, 226, 74}, {898, 498, 226, 74},
  }};
  for (std::size_t i = 0; i < positions.size(); ++i) {
    const auto name = kControllerButtons[i];
    const bool selected = std::ranges::find(*chord_, name) != chord_->end();
    auto* key = button(positions[i], controller_button_name(name), {Kind::ChordButton, i}, selected, selected);
    lv_obj_set_style_radius(key, i < 4 || i >= 10 ? 36 : 12, 0);
  }
}

void LvglHome::Screen::toggle_chord_button(std::size_t index) {
  const auto button = kControllerButtons[index];
  const auto it = std::ranges::find(*chord_, button);
  if (it != chord_->end()) chord_->erase(it);
  else chord_->emplace_back(button);
  render(Target{Kind::ChordButton, index});
}

void LvglHome::Screen::save_chord(bool inherit) {
  if (!inherit && chord_->size() < 2) {
    notice(tr("controller.minButtons"));
    return;
  }
  const bool saved = state_.page == HomePage::GameDetails
      ? save_game([this, inherit](PerGameConfig& c) { c.controller.exit_combo = inherit ? std::nullopt : chord_; })
      : save_global([this](GlobalConfig& c) { c.input.exit_combo = *chord_; });
  if (!saved) return;
  chord_.reset();
  render(std::exchange(chord_return_, std::nullopt));
}

}  // namespace nxrpg::launcher::views
