#include "launcher/views/full_memory_guide.hpp"

#include <utility>

#include "lvgl.h"
#include "launcher/services/home_shortcut.h"

namespace nxrpg::launcher::views {
namespace {

constexpr int kLeft = 64;
constexpr lv_color_t kInk = LV_COLOR_MAKE(244, 246, 245);
constexpr lv_color_t kText = LV_COLOR_MAKE(24, 40, 39);
constexpr lv_color_t kMuted = LV_COLOR_MAKE(77, 96, 94);
constexpr lv_color_t kAccent = LV_COLOR_MAKE(0, 103, 91);
constexpr lv_color_t kWarning = LV_COLOR_MAKE(143, 60, 30);

lv_obj_t* line(lv_obj_t* parent, const std::string& text, const lv_font_t* font, lv_color_t color) {
  auto* label = lv_label_create(parent);
  lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
  lv_obj_set_style_text_color(label, color, LV_PART_MAIN);
  lv_label_set_text(label, text.c_str());
  return label;
}

}  // namespace

FullMemoryGuide::FullMemoryGuide(lv_obj_t* screen, LvglHome::Fonts fonts, const I18nService& i18n)
    : root_(lv_obj_create(screen)) {
  lv_obj_remove_style_all(root_);
  lv_obj_set_pos(root_, 0, 0);
  lv_obj_set_size(root_, kHomeWidth, kHomeHeight);
  lv_obj_set_scrollable(root_, false);
  lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_bg_color(root_, kInk, LV_PART_MAIN);

  auto layer = [&] {
    auto* layer = lv_obj_create(root_);
    lv_obj_remove_style_all(layer);
    lv_obj_set_scrollable(layer, false);
    lv_obj_set_size(layer, kHomeWidth, kHomeHeight);
    return layer;
  };
  guide_ = layer();
  confirm_ = layer();
  result_ = layer();
  auto* page = guide_;
  auto text = [&](int x, int y, int width, const std::string& value, const lv_font_t* font, lv_color_t color) {
    auto* label = line(page, value, font, color);
    lv_obj_set_pos(label, x, y);
    lv_obj_set_width(label, width);
    return label;
  };
  text(kLeft, 60, 320, "nx.rpg", fonts.heading, kAccent);
  text(kLeft, 170, 422, i18n.translate("startup.full_memory", "Full-memory mode required"), fonts.heading, kText);
  text(kLeft, 294, 420, i18n.translate("startup.album_blocked", "nx.rpg cannot run in Album mode."), fonts.body, kMuted);
  text(540, 170, 674, i18n.translate("startup.hold_r",
       "Return to HOME. Hold R while opening an installed game until Homebrew Menu appears, then open nx.rpg."),
       fonts.body, kText);
  text(540, 309, 674, i18n.translate("startup.shortcut_tip", "You can also create a HOME shortcut here."),
       fonts.small, kMuted);
  text(540, 437, 674, i18n.translate("startup.ban_title", "Ban risk"), fonts.body, kWarning);
  text(540, 491, 674, i18n.translate("startup.ban_notice",
       "Using custom firmware or an unofficial HOME shortcut with Nintendo services may result in a console or account restriction. Full-memory mode does not remove this risk."),
       fonts.small, kMuted);

  auto button = [&](int x, int y, int width, const std::string& caption, bool filled) {
    auto* obj = lv_button_create(page);
    lv_obj_remove_style_all(obj);
    lv_obj_set_scrollable(obj, false);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, width, 64);
    lv_obj_set_style_bg_color(obj, filled ? kAccent : lv_color_white(), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(obj, 6, 0);
    lv_obj_set_style_outline_color(obj, kAccent, 0);
    lv_obj_set_style_outline_pad(obj, 3, 0);
    lv_obj_center(line(obj, caption, fonts.body, filled ? kInk : kText));
    lv_obj_add_event_cb(obj, [](lv_event_t* event) {
      auto* self = static_cast<FullMemoryGuide*>(lv_event_get_user_data(event));
      auto* target = lv_event_get_current_target(event);
      self->select(target == self->create_ || target == self->accept_);
      self->press(HomeKey::Confirm);
    }, LV_EVENT_CLICKED, this);
    return obj;
  };
  const auto create = i18n.translate("shortcut.create", "Create Shortcut");
  create_ = button(kLeft, 494, 410, create, false);
  exit_ = button(kLeft, 592, 410, i18n.translate("startup.exit", "Exit nx.rpg"), true);

  page = confirm_;
  text(140, 101, 1000, i18n.translate("shortcut.confirm", "Create an nx.rpg shortcut?"), fonts.heading, kText);
  text(140, 195, 1000, i18n.translate("shortcut.target", "Add this launcher to HOME on a compatible system:") +
       "\n" + NXRPG_SHORTCUT_LAUNCHER_PATH, fonts.body, kText);
  text(140, 336, 1000, i18n.translate("startup.ban_title", "Ban risk"), fonts.body, kWarning);
  text(140, 389, 1000, i18n.translate("startup.ban_notice", "Using unofficial shortcuts online may result in a console or account ban."),
       fonts.body, kMuted);
  cancel_ = button(140, 556, 486, i18n.translate("actions.cancel", "Cancel"), false);
  accept_ = button(654, 556, 486, create, true);

  page = result_;
  text(140, 140, 1000, i18n.translate("shortcut.title", "HOME Menu Shortcut"), fonts.heading, kAccent);
  message_ = text(140, 245, 1000, "", fonts.body, kText);
  auto* back = button(140, 540, 410, i18n.translate("actions.back", "Back"), true);
  lv_obj_set_style_outline_width(back, 2, 0);
  show(Page::Guide);
}

FullMemoryGuide::~FullMemoryGuide() { lv_obj_delete(root_); }

void FullMemoryGuide::select(bool primary) {
  primary_ = primary;
  lv_obj_set_style_outline_width(create_, primary ? 2 : 0, 0);
  lv_obj_set_style_outline_width(exit_, primary ? 0 : 2, 0);
  lv_obj_set_style_outline_width(accept_, primary ? 2 : 0, 0);
  lv_obj_set_style_outline_width(cancel_, primary ? 0 : 2, 0);
}

void FullMemoryGuide::show(Page page) {
  page_ = page;
  lv_obj_set_hidden(guide_, page != Page::Guide);
  lv_obj_set_hidden(confirm_, page != Page::Confirm);
  lv_obj_set_hidden(result_, page != Page::Result);
  select(false);
}

bool FullMemoryGuide::take_shortcut_request() {
  return std::exchange(requested_, false);
}

void FullMemoryGuide::show_result(const std::string& message) {
  lv_label_set_text(message_, message.c_str());
  show(Page::Result);
}

void FullMemoryGuide::press(HomeKey key) {
  if (page_ == Page::Pending || exit_requested_) return;
  if (key == HomeKey::Back) {
    if (page_ == Page::Guide) exit_requested_ = true;
    else show(Page::Guide);
  } else if (page_ == Page::Guide) {
    if (key == HomeKey::Up || key == HomeKey::Down) select(key == HomeKey::Up);
    if (key == HomeKey::Confirm) {
      if (primary_) show(Page::Confirm);
      else exit_requested_ = true;
    }
  } else if (page_ == Page::Confirm) {
    if (key == HomeKey::Left || key == HomeKey::Right) select(key == HomeKey::Right);
    if (key == HomeKey::Confirm) {
      if (!primary_) show(Page::Guide);
      else {
        page_ = Page::Pending;
        requested_ = true;
      }
    }
  } else if (key == HomeKey::Confirm) show(Page::Guide);
}

}  // namespace nxrpg::launcher::views
