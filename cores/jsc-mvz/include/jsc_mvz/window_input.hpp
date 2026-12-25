#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace nxrpg::jsc_mvz {

struct InputFrameState {
  std::uint64_t buttons_held = 0;
  std::uint64_t buttons_down = 0;
  std::uint64_t buttons_up = 0;
  float left_stick_x = 0.0f;
  float left_stick_y = 0.0f;
  std::uint32_t touch_count = 0;
  float touch_x[2] = {0.0f, 0.0f};
  float touch_y[2] = {0.0f, 0.0f};
};

/// Pure libnx window, HID input, and software keyboard abstraction (zero SDL2/GLFW dependency).
class IWindowInput {
 public:
  virtual ~IWindowInput() = default;

  virtual bool initialize(std::uint32_t width, std::uint32_t height) = 0;
  virtual void shutdown() = 0;

  /// Returns platform native window handle (`NWindow*` on Switch, `nullptr` on host stub).
  [[nodiscard]] virtual void* native_window_handle() noexcept = 0;

  [[nodiscard]] virtual bool applet_main_loop() = 0;
  virtual InputFrameState poll_input() = 0;
  [[nodiscard]] virtual std::optional<std::string> show_software_keyboard(
      std::string_view header_utf8,
      std::string_view initial_text_utf8,
      std::uint32_t max_length) = 0;
};

/// Creates the pure libnx (nwindow/hid/swkbd) window/input driver on Switch, or a host stub on desktop.
[[nodiscard]] std::unique_ptr<IWindowInput> create_window_input();

}  // namespace nxrpg::jsc_mvz
