#pragma once

#ifdef NXRPG_HAS_BOREALIS

#include <algorithm>
#include <memory>

#include <borealis.hpp>

#include "launcher/services/config_service.hpp"
#include "launcher/services/i18n_service.hpp"

namespace nxrpg::launcher::views {

inline void add_controller_settings(
    brls::Box* box, std::shared_ptr<I18nService> i18n, std::filesystem::path root,
    const ControllerBindings& global, const ControllerOverrides* game = nullptr,
    const std::string& game_id = {}) {
  const auto inherit = i18n->translate("controller.inherit", "Inherit global");
  const auto save_error = [i18n] {
    brls::Application::notify(i18n->translate("controller.saveError", "Could not save controller settings."));
  };
  const auto save = [root, game_id, save_error](auto update) {
    bool ok;
    if (game_id.empty()) {
      auto config = ConfigService::load_global(root);
      ControllerOverrides change;
      update(change);
      change.apply_to(config.input);
      ok = ConfigService::save_global(root, config);
    } else {
      auto config = ConfigService::load_per_game(root, game_id);
      update(config.controller);
      ok = ConfigService::save_per_game(root, game_id, config);
    }
    if (!ok) save_error();
    return ok;
  };

  auto* header = new brls::Header();
  header->setTitle(i18n->translate("controller.title", "Game controller"));
  box->addView(header);

  const std::vector<std::string> button_options(kControllerButtons.begin(), kControllerButtons.end());
  for (const auto& action : kControllerActions) {
    const auto& global_button = global.*action.binding;
    auto options = button_options;
    std::optional<std::string> initial = global_button;
    if (game) {
      options.insert(options.begin(), inherit + " (" + global_button + ")");
      initial = game->*action.override_field;
    }
    const auto selected = initial ? std::ranges::find(options, *initial) : options.begin();
    const int index = selected == options.end() ? 0 : static_cast<int>(selected - options.begin());
    auto* cell = new brls::SelectorCell();
    cell->init(i18n->translate("controller." + std::string(action.key), action.key), options, index,
               [cell, current_index = index, save, action, per_game = (game != nullptr)](int next) mutable {
                 const auto offset = next - (per_game ? 1 : 0);
                 const bool ok = save([&](ControllerOverrides& config) {
                   auto& binding = config.*action.override_field;
                   if (offset < 0) binding.reset();
                   else binding = kControllerButtons[static_cast<std::size_t>(offset)];
                 });
                 if (ok) current_index = next;
                 else cell->setSelection(current_index, true);
               });
    box->addView(cell);
  }

  const auto chord_label = i18n->translate("controller.exitCombo", "Return to launcher chord");
  auto* chord_cell = new brls::DetailCell();
  chord_cell->setText(chord_label);
  const auto global_chord = global.exit_combo;
  const auto describe_chord = [inherit, global_chord](const std::optional<std::vector<std::string>>& chord) {
    std::string text;
    for (const auto& button : chord ? *chord : global_chord) {
      if (!text.empty()) text += " + ";
      text += button;
    }
    return chord ? text : inherit + " (" + text + ")";
  };
  using Chord = std::optional<std::vector<std::string>>;
  auto stored_chord = std::make_shared<Chord>(game ? game->exit_combo : Chord{global_chord});
  chord_cell->setDetailText(describe_chord(*stored_chord));
  chord_cell->registerClickAction([=, per_game = (game != nullptr)](brls::View*) {
    const auto commit = [=](Chord chord) {
      if (save([&](ControllerOverrides& config) { config.exit_combo = chord; })) {
        *stored_chord = std::move(chord);
        chord_cell->setDetailText(describe_chord(*stored_chord));
        brls::Application::popActivity();
      }
      return true;
    };
    auto* scroll = new brls::ScrollingFrame();
    auto* rows = new brls::Box(brls::Axis::COLUMN);
    rows->setPadding(24);
    const auto& current = stored_chord->value_or(global_chord);
    std::vector<brls::BooleanCell*> toggles;
    for (auto button : kControllerButtons) {
      auto* toggle = new brls::BooleanCell();
      toggle->init(std::string(button), std::ranges::find(current, button) != current.end(), [](bool) {});
      rows->addView(toggle);
      toggles.push_back(toggle);
    }
    auto* frame = new brls::AppletFrame(scroll);
    frame->setTitle(chord_label);
    auto save_selection = [=](brls::View*) {
      std::vector<std::string> selection;
      for (std::size_t i = 0; i < toggles.size(); ++i) {
        if (toggles[i]->isOn()) selection.emplace_back(kControllerButtons[i]);
      }
      if (selection.size() < 2) {
        brls::Application::notify(i18n->translate("controller.minButtons", "Select at least two different buttons."));
        return true;
      }
      return commit(std::move(selection));
    };
    const auto save_label = i18n->translate("controller.save", "Save chord");
    auto* save_cell = new brls::DetailCell();
    save_cell->setText(save_label);
    save_cell->registerClickAction(save_selection);
    rows->addView(save_cell);
    frame->registerAction(save_label, brls::BUTTON_X, save_selection);
    if (per_game) {
      auto use_global = [commit](brls::View*) { return commit(std::nullopt); };
      auto* inherit_cell = new brls::DetailCell();
      inherit_cell->setText(inherit);
      inherit_cell->registerClickAction(use_global);
      rows->addView(inherit_cell);
      frame->registerAction(inherit, brls::BUTTON_Y, use_global);
    }
    scroll->setContentView(rows);
    brls::Application::pushActivity(new brls::Activity(frame));
    return true;
  });
  box->addView(chord_cell);
}

}  // namespace nxrpg::launcher::views

#endif  // NXRPG_HAS_BOREALIS
