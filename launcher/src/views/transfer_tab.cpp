#include "launcher/views/transfer_tab.hpp"

#include <algorithm>
#include <cstdio>

#include "launcher/views/zip_install_text.hpp"

namespace nxrpg::launcher::views {

#ifdef NXRPG_HAS_BOREALIS

namespace {

std::string format_speed(double bytes_per_second) {
  char buffer[48];
  if (bytes_per_second >= 1024.0 * 1024.0) {
    std::snprintf(buffer, sizeof buffer, "%.1f MB/s", bytes_per_second / (1024.0 * 1024.0));
  } else if (bytes_per_second >= 1024.0) {
    std::snprintf(buffer, sizeof buffer, "%.0f KB/s", bytes_per_second / 1024.0);
  } else {
    std::snprintf(buffer, sizeof buffer, "%.0f B/s", bytes_per_second);
  }
  return buffer;
}

}  // namespace

class TransferTab::RefreshTask : public brls::RepeatingTask {
 public:
  explicit RefreshTask(TransferTab* tab) : brls::RepeatingTask(500), tab_(tab) {}
  void run() override { tab_->refresh(); }

 private:
  TransferTab* tab_;
};

TransferTab::TransferTab(std::shared_ptr<I18nService> i18n,
                         std::shared_ptr<TransferService> transfer,
                         std::shared_ptr<ZipInstallService> zip_install,
                         std::filesystem::path sd_root,
                         std::function<void(std::string)> open_library)
    : brls::Box(brls::Axis::COLUMN),
      i18n_(std::move(i18n)),
      transfer_(std::move(transfer)),
      zip_install_(std::move(zip_install)),
      sd_root_(std::move(sd_root)),
      open_library_(std::move(open_library)) {
  setGrow(1.0f);
  auto* scroll = new brls::ScrollingFrame();
  scroll->setGrow(1.0f);
  auto* content = new brls::Box(brls::Axis::COLUMN);
  content->setPadding(24);
  scroll->setContentView(content);
  addView(scroll);

  auto* header = new brls::Header();
  header->setTitle(i18n_->translate("tabs.transfer", "File Transfer"));
  content->addView(header);

  auto add_note = [content](const std::string& text, float bottom) {
    auto* label = new brls::Label();
    label->setSingleLine(false);
    label->setFontSize(16);
    label->setText(text);
    label->setMarginBottom(bottom);
    content->addView(label);
    return label;
  };

  add_note(i18n_->translate("transfer.intro",
      "Shares switch/nx.rpg/. Both switches can be on at once and keep running "
      "on other pages; they stop when switched off, before a game launches, "
      "or when nx.rpg exits."), 12);

  mtp_toggle_ = new brls::BooleanCell();
  mtp_toggle_->init(i18n_->translate("transfer.mtp", "USB MTP"),
                    transfer_->active(TransferService::Mode::Mtp),
                    [this](bool on) { set_mode(TransferService::Mode::Mtp, on); });
  content->addView(mtp_toggle_);
  mtp_status_ = add_note({}, 16);

  ftp_toggle_ = new brls::BooleanCell();
  ftp_toggle_->init(i18n_->translate("transfer.ftp", "LAN FTP"),
                    transfer_->active(TransferService::Mode::Ftp),
                    [this](bool on) { set_mode(TransferService::Mode::Ftp, on); });
  content->addView(ftp_toggle_);
  ftp_status_ = add_note({}, 16);

  auto* zip_header = new brls::Header();
  zip_header->setTitle(i18n_->translate("zip.archives", "Install Archives"));
  content->addView(zip_header);
  zip_status_ = add_note({}, 12);
  zip_open_library_ = new brls::Button();
  zip_open_library_->setText(i18n_->translate("zip.open_library", "View in Game Library"));
  zip_open_library_->registerClickAction([this](brls::View*) {
    const auto status = zip_install_->status();
    if (status.installed) {
      brls::sync([open = open_library_, id = status.installed->id] { open(id); });
    }
    return true;
  });
  content->addView(zip_open_library_);
  zip_cancel_ = new brls::Button();
  const auto cancel = i18n_->translate("zip.cancel", "Cancel installation");
  zip_cancel_->setText(cancel);
  zip_cancel_->registerAction(cancel, brls::BUTTON_A, [this](brls::View*) {
    zip_install_->cancel();
    return true;
  });
  content->addView(zip_cancel_);
  zip_empty_ = add_note(i18n_->translate("zip.empty", "Upload a ZIP, RAR or 7Z file to switch/nx.rpg/games/."), 8);
  zip_list_ = new brls::Box(brls::Axis::COLUMN);
  content->addView(zip_list_);

  refresh();
  task_ = std::make_unique<RefreshTask>(this);
  task_->start();
}

TransferTab::~TransferTab() {
  if (task_) task_->stop();
}

void TransferTab::focus_mode(TransferService::Mode mode) {
  brls::Application::giveFocus(mode == TransferService::Mode::Mtp ? mtp_toggle_ : ftp_toggle_);
}

void TransferTab::set_mode(TransferService::Mode mode, bool on) {
  brls::BooleanCell* cell = mode == TransferService::Mode::Mtp ? mtp_toggle_ : ftp_toggle_;
  if (!on) {
    transfer_->stop(mode);
    refresh();
    return;
  }
  if (zip_install_->status().result == ZipInstallService::Result::Installing) {
    cell->setOn(false, true);
    brls::Application::notify(i18n_->translate("zip.busy", "Archive installation is in progress."));
    return;
  }
  std::string error = transfer_->start(mode, sd_root_);
  if (!error.empty()) {
    cell->setOn(false, true);
    brls::Application::notify(
        i18n_->translate("transfer.error", "Could not start transfer") + ": " + error);
  }
  refresh();
}

void TransferTab::refresh() {
  const TransferService::Status status = transfer_->status();
  if (mtp_toggle_->isOn() != status.mtp.active) mtp_toggle_->setOn(status.mtp.active, false);
  if (ftp_toggle_->isOn() != status.ftp.active) ftp_toggle_->setOn(status.ftp.active, false);
  mtp_status_->setText(describe(status.mtp, {}));
  ftp_status_->setText(describe(status.ftp, status.ftp_address));
  refresh_installer();
}

void TransferTab::start_install(const std::string& archive) {
  if (zip_install_->status().result == ZipInstallService::Result::Installing) return;
  std::string message = archive + "\n\n" + i18n_->translate("zip.cleanup_after_install",
      "The source archive is deleted after a successful installation.");
  const bool stop_transfer = transfer_->any_active();
  if (stop_transfer) message += "\n\n" + i18n_->translate("zip.stop_transfer");
  auto* dialog = new brls::Dialog(message);
  dialog->addButton(i18n_->translate("actions.cancel", "Cancel"), [] {});
  dialog->addButton(stop_transfer ? i18n_->translate("zip.stop_and_install", "Stop Transfer & Install")
                                  : i18n_->translate("zip.install", "Install"),
      [this, archive] {
        transfer_->stop_all();
        (void)zip_install_->start(archive);
        refresh();
      });
  dialog->open();
}

void TransferTab::show_installed_actions(const ZipInstallService::Archive& archive) {
  if (!archive.installed || zip_install_->status().result == ZipInstallService::Result::Installing) return;
  const auto& game = *archive.installed;
  auto* dialog = new brls::Dialog(game.title + " [" + std::string(to_string(game.engine)) + "]\ngames/" + game.folder);
  dialog->addButton(i18n_->translate("zip.open_library", "View in Game Library"),
      [open = open_library_, id = game.id] { brls::sync([open, id] { open(id); }); });
  dialog->addButton(i18n_->translate("zip.remove_source", "Delete Source Archive"),
      [this, name = archive.name] { confirm_remove_archive(name); });
  dialog->addButton(i18n_->translate("actions.back", "Back"), [] {});
  dialog->open();
}

void TransferTab::confirm_remove_archive(const std::string& archive) {
  if (transfer_->any_active()) {
    brls::Application::notify(i18n_->translate("zip.stop_to_remove", "Turn off MTP and FTP before deleting an archive."));
    return;
  }
  auto* confirm = new brls::Dialog(i18n_->translate("zip.confirm_remove",
      "Delete only the source archive? The installed game and saves will be kept.") + "\n" + archive);
  confirm->addButton(i18n_->translate("actions.cancel", "Cancel"), [] {});
  confirm->addButton(i18n_->translate("zip.remove_source", "Delete Source Archive"), [this, archive] {
    const bool removed = !transfer_->any_active() && zip_install_->remove_installed_archive(archive);
    brls::Application::notify(removed
        ? i18n_->translate("zip.removed", "Source archive deleted.")
        : i18n_->translate("zip.remove_failed", "Could not delete the source archive. Check the archive and installed folder."));
    // The timer refreshes the rows after the dialog restores its original focus.
  });
  confirm->open();
}

void TransferTab::refresh_installer() {
  // A dialog restores the previous focused row when it closes.
  auto* parent = getParentActivity();
  const auto activities = brls::Application::getActivitiesStack();
  if (parent && !activities.empty() && activities.back() != parent) return;
  using Result = ZipInstallService::Result;
  const auto status = zip_install_->status();
  const bool installing = status.result == Result::Installing;
  const bool can_open_library = status.result == Result::Installed && status.installed.has_value();
  const bool status_action_had_focus = (!installing && zip_cancel_->isFocused()) ||
                                       (!can_open_library && zip_open_library_->isFocused());
  zip_cancel_->setVisibility(installing ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
  zip_open_library_->setVisibility(can_open_library ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
  std::string message = describe_zip_result(*i18n_, status.result);
  if (installing) {
    message += " " + status.archive + "\n" + format_bytes(status.extracted) + " / " + format_bytes(status.total);
    if (!status.file.empty()) message += "\n" + status.file;
  } else if (can_open_library) {
    const auto& game = *status.installed;
    message += "\n" + game.title + " [" + std::string(to_string(game.engine)) + "]\ngames/" + game.folder;
    message += "\n" + describe_zip_cleanup(*i18n_, status.source_removed);
  }
  if (installing || status.result == Result::NoSpace) {
    message += "\n" + i18n_->translate("zip.free_space", "Available space") + "  " +
        (status.free_space ? format_bytes(*status.free_space) : i18n_->translate("zip.unknown_space", "Unknown"));
  }
  zip_status_->setText(message);
  zip_status_->setVisibility(message.empty() ? brls::Visibility::GONE : brls::Visibility::VISIBLE);

  auto archives = zip_install_->archives();
  const bool had_archive_focus = std::ranges::any_of(zip_list_->getChildren(), [](brls::View* row) {
    return row->isFocused();
  });
  if (installing && had_archive_focus) brls::Application::giveFocus(zip_cancel_);
  if (archives_ != archives) {
    auto& children = zip_list_->getChildren();
    std::string focused_name;
    for (std::size_t i = 0; i < children.size(); ++i) {
      if (children[i]->isFocused()) {
        focused_name = archives_[i].name;
        brls::Application::giveFocus(ftp_toggle_);
        break;
      }
    }
    archives_ = std::move(archives);
    zip_list_->clearViews();
    brls::Button* restore_focus = nullptr;
    for (const auto& archive : archives_) {
      auto* button = new brls::Button();
      button->setText("[" + describe_archive_state(*i18n_, archive) + "] " + archive.name);
      button->setFontSize(18);
      button->setMarginBottom(6);
      button->registerClickAction([this, archive](brls::View*) {
        if (archive.installed) show_installed_actions(archive);
        else if (archive.name_conflict) {
          brls::Application::notify(archive.incomplete ? i18n_->translate("zip.interrupted", "Incomplete installation")
                                                       : describe_zip_result(*i18n_, Result::DestinationExists));
        } else start_install(archive.name);
        return true;
      });
      zip_list_->addView(button);
      if (archive.name == focused_name) restore_focus = button;
    }
    if (restore_focus) brls::Application::giveFocus(restore_focus);
  }
  zip_empty_->setVisibility(archives_.empty() ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
  for (auto* child : zip_list_->getChildren()) {
    static_cast<brls::Button*>(child)->setState(installing ? brls::ButtonState::DISABLED : brls::ButtonState::ENABLED);
  }
  if (status_action_had_focus) {
    if (can_open_library) brls::Application::giveFocus(zip_open_library_);
    else if (!archives_.empty()) brls::Application::giveFocus(zip_list_->getChildren().front());
    else brls::Application::giveFocus(ftp_toggle_);
  }
}

std::string TransferTab::describe(const TransferService::ServiceStatus& status,
                                  const std::string& address) const {
  if (!status.active) return i18n_->translate("transfer.off", "Off");

  std::string text;
  const bool stopped_with_error = !status.running && !status.error.empty();
  if (stopped_with_error) {
    text = i18n_->translate("transfer.error_short", "Error") + ": " + status.error;
  } else if (status.connected) {
    text = i18n_->translate("transfer.connected", "Connected");
    if (!status.peer.empty()) text += ": " + status.peer;
  } else {
    text = i18n_->translate("transfer.waiting", "Waiting for a connection");
  }
  if (!address.empty() && !stopped_with_error) {
    text += "\n" + i18n_->translate("transfer.address", "Address") + ": " + address + "  (" +
            i18n_->translate("transfer.anonymous", "anonymous, no password") + ")";
  }
  if (status.running && !status.error.empty()) {
    text += "\n" + i18n_->translate("transfer.error_short", "Error") + ": " + status.error;
  }
  if (!status.file.empty()) {
    text += "\n" + i18n_->translate("transfer.file", "File") + ": " + status.file;
  }
  std::string activity =
      i18n_->translate("transfer.speed", "Speed") + ": " + format_speed(status.bytes_per_second);
  if (status.files) {
    activity += "  |  " + i18n_->translate("transfer.received", "Received") + ": " +
                std::to_string(status.files) + " " +
                i18n_->translate("transfer.files", "files") + " (" + format_bytes(status.bytes) + ")";
  }
  text += "\n" + activity;
  return text;
}

#endif  // NXRPG_HAS_BOREALIS

}  // namespace nxrpg::launcher::views
