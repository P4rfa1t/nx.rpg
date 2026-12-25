#include "jsc_mvz/window_input.hpp"

#include <algorithm>
#include <vector>

#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
#include <switch.h>
#endif

namespace nxrpg::jsc_mvz {

namespace {

#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
class SwitchWindowInput final : public IWindowInput {
 public:
  ~SwitchWindowInput() override { shutdown(); }

  bool initialize(std::uint32_t width, std::uint32_t height) override {
    if (initialized_) return true;
    window_ = nwindowGetDefault();
    if (!window_) return false;
    if (width > 0 && height > 0) {
      nwindowSetDimensions(window_, width, height);
    }
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad_);
    hidInitializeTouchScreen();
    initialized_ = true;
    return true;
  }

  void shutdown() override {
    window_ = nullptr;
    initialized_ = false;
  }

  void* native_window_handle() noexcept override { return window_; }

  bool applet_main_loop() override { return appletMainLoop(); }

  InputFrameState poll_input() override {
    InputFrameState out{};
    if (!initialized_) return out;

    padUpdate(&pad_);
    out.buttons_held = padGetButtons(&pad_);
    out.buttons_down = padGetButtonsDown(&pad_);
    out.buttons_up = padGetButtonsUp(&pad_);

    const HidAnalogStickState left = padGetStickPos(&pad_, 0);
    out.left_stick_x = std::clamp(static_cast<float>(left.x) / 32767.0f, -1.0f, 1.0f);
    out.left_stick_y = std::clamp(static_cast<float>(left.y) / 32767.0f, -1.0f, 1.0f);

    HidTouchScreenState touch_state{};
    if (hidGetTouchScreenStates(&touch_state, 1) > 0 && touch_state.count > 0) {
      const std::uint32_t n = std::min<std::uint32_t>(touch_state.count, 2u);
      out.touch_count = n;
      for (std::uint32_t i = 0; i < n; ++i) {
        out.touch_x[i] = static_cast<float>(touch_state.touches[i].x);
        out.touch_y[i] = static_cast<float>(touch_state.touches[i].y);
      }
    }
    return out;
  }

  std::optional<std::string> show_software_keyboard(
      std::string_view header_utf8,
      std::string_view initial_text_utf8,
      std::uint32_t max_length) override {
    SwkbdConfig kbd{};
    if (R_FAILED(swkbdCreate(&kbd, 0))) return std::nullopt;
    swkbdConfigMakePresetDefault(&kbd);
    const std::string header(header_utf8);
    const std::string initial(initial_text_utf8);
    if (!header.empty()) swkbdConfigSetHeaderText(&kbd, header.c_str());
    if (!initial.empty()) swkbdConfigSetInitialText(&kbd, initial.c_str());
    const std::uint32_t clamped = std::clamp<std::uint32_t>(max_length, 1u, 500u);
    swkbdConfigSetStringLenMax(&kbd, clamped);

    std::vector<char> buf(static_cast<std::size_t>(clamped) * 4 + 16, '\0');
    const Result rc = swkbdShow(&kbd, buf.data(), buf.size());
    swkbdClose(&kbd);
    if (R_FAILED(rc)) return std::nullopt;
    return std::string(buf.data());
  }

 private:
  NWindow* window_ = nullptr;
  PadState pad_{};
  bool initialized_ = false;
};
#else
class HostWindowInput final : public IWindowInput {
 public:
  bool initialize(std::uint32_t width, std::uint32_t height) override {
    initialized_ = (width > 0 && height > 0);
    return initialized_;
  }
  void shutdown() override { initialized_ = false; }
  void* native_window_handle() noexcept override { return nullptr; }
  bool applet_main_loop() override { return initialized_; }
  InputFrameState poll_input() override { return InputFrameState{}; }
  std::optional<std::string> show_software_keyboard(
      std::string_view /*header_utf8*/,
      std::string_view initial_text_utf8,
      std::uint32_t /*max_length*/) override {
    return std::string(initial_text_utf8);
  }

 private:
  bool initialized_ = false;
};
#endif

}  // namespace

std::unique_ptr<IWindowInput> create_window_input() {
#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
  return std::make_unique<SwitchWindowInput>();
#else
  return std::make_unique<HostWindowInput>();
#endif
}

}  // namespace nxrpg::jsc_mvz
