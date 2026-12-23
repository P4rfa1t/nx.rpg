#pragma once

#include <array>
#include <optional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace nxrpg {

class JsonValue;

inline constexpr std::array<std::string_view, 12> kControllerButtons = {
    "A", "B", "X", "Y", "L", "R", "ZL", "ZR", "PLUS", "MINUS", "LSTICK", "RSTICK"};

using KeyboardMap = std::map<std::string, std::string>;

struct ControllerBindings {
  bool analog_dash = false;
  KeyboardMap keyboard;
  std::string menu = "X";
  std::string page_up = "L";
  std::string page_down = "R";
  std::string auxiliary = "Y";
  std::vector<std::string> exit_combo = {"L", "R", "PLUS"};

  void write_to(JsonValue& input) const;
};

struct ControllerOverrides {
  std::optional<bool> analog_dash;
  KeyboardMap keyboard;
  std::optional<std::string> menu;
  std::optional<std::string> page_up;
  std::optional<std::string> page_down;
  std::optional<std::string> auxiliary;
  std::optional<std::vector<std::string>> exit_combo;

  [[nodiscard]] static ControllerOverrides read_from(const JsonValue& input);
  void apply_to(ControllerBindings& bindings) const;
  void write_to(JsonValue& input) const;
};

struct ControllerAction {
  std::string_view key;
  std::string ControllerBindings::*binding;
  std::optional<std::string> ControllerOverrides::*override_field;
};

inline constexpr std::array<ControllerAction, 4> kControllerActions = {{
    {"menu", &ControllerBindings::menu, &ControllerOverrides::menu},
    {"pageUp", &ControllerBindings::page_up, &ControllerOverrides::page_up},
    {"pageDown", &ControllerBindings::page_down, &ControllerOverrides::page_down},
    {"auxiliary", &ControllerBindings::auxiliary, &ControllerOverrides::auxiliary},
}};

}  // namespace nxrpg
