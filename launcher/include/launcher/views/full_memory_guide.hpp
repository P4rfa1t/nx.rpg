#pragma once

#include "launcher/views/lvgl_home.hpp"

namespace nxrpg::launcher::views {

// Separate from the launcher: no library, config, transfer, or launch requests.
class FullMemoryGuide {
 public:
  FullMemoryGuide(_lv_obj_t* screen, LvglHome::Fonts fonts, const I18nService& i18n);
  ~FullMemoryGuide();
  FullMemoryGuide(const FullMemoryGuide&) = delete;
  FullMemoryGuide& operator=(const FullMemoryGuide&) = delete;

  void press(HomeKey key);
  [[nodiscard]] bool take_shortcut_request();
  void show_result(const std::string& message);
  [[nodiscard]] bool exit_requested() const { return exit_requested_; }

 private:
  enum class Page { Guide, Confirm, Pending, Result };
  void show(Page page);
  void select(bool primary);
  _lv_obj_t* root_;
  _lv_obj_t* guide_;
  _lv_obj_t* confirm_;
  _lv_obj_t* result_;
  _lv_obj_t* message_;
  _lv_obj_t* create_;
  _lv_obj_t* exit_;
  _lv_obj_t* cancel_;
  _lv_obj_t* accept_;
  Page page_ = Page::Guide;
  bool primary_ = false;
  bool requested_ = false;
  bool exit_requested_ = false;
};

int run_switch_full_memory_guide();

}  // namespace nxrpg::launcher::views
