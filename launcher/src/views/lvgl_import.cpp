#include "nxrpg/paths.hpp"
#include "lvgl_home_screen.hpp"

#include <algorithm>

#include "launcher/views/zip_install_text.hpp"

namespace nxrpg::launcher::views {
namespace {

void set_text(lv_obj_t* label, const std::string& value) {
  if (value != lv_label_get_text(label)) lv_label_set_text(label, value.c_str());
}

}  // namespace

std::size_t LvglHome::Screen::pending_count() const {
  return static_cast<std::size_t>(std::ranges::count_if(archives_, &ZipInstallService::Archive::pending));
}

std::string LvglHome::Screen::archive_count() const {
  auto message = tr("zip.discovered");
  constexpr std::string_view count = "{count}";
  if (const auto at = message.find(count); at != std::string::npos) {
    message.replace(at, count.size(), std::to_string(pending_count()));
  }
  return message;
}

void LvglHome::Screen::draw_import() {
  const auto path = nxrpg::paths::utf8((ctx_.sd_path() / "games"));
  const auto display_path = path.starts_with("sdmc:/") ? path.substr(6) + "/" : path + "/";
  text(tr("home.import_directory"), kMargin, 119, 280, fonts_.body, kMuted);
  ellipsize(text(display_path, 346, 106, 870, fonts_.heading), fonts_.heading->line_height);
  ellipsize(text(tr("home.import_hint"), 346, 161, 870, fonts_.small, kMuted), 48);
  draw_transfer({kMargin, 218, kContentWidth, 136}, TransferService::Mode::Mtp, mtp_labels_);
  draw_transfer({kMargin, 370, kContentWidth, 136}, TransferService::Mode::Ftp, ftp_labels_);
  update_transfer_labels();

  const bool installing = install_status_.result == ZipResult::Installing;
  const bool pending = pending_count() != 0;
  const std::string status = installing ? tr("zip.view_progress") : pending ? archive_count() : tr("zip.archives");
  button({kMargin, 543, 562, 68}, status, {Kind::Archives}, false, installing || pending);
  button({635, 543, 325, 68}, "X  " + tr("actions.rescan"), {Kind::Refresh});
  button({975, 543, 261, 68}, tr("transfer.help"), {Kind::TransferHelp});
}

void LvglHome::Screen::draw_transfer(Rect bounds, TransferService::Mode mode, TransferLabels& labels) {
  const bool mtp = mode == TransferService::Mode::Mtp;
  const int y = bounds.y;
  block(root_, bounds, kPanel);
  text(tr(mtp ? "transfer.mtp" : "home.wifi_ftp"), 68, y + 23, 250, fonts_.heading);
  labels.state = text({}, 68, y + 82, 252, fonts_.small, kMuted);
  ellipsize(labels.state, fonts_.small->line_height);
  block(root_, {322, y + 20, 1, 96}, kLine);
  labels.instruction = text({}, 346, y + 13, 546, fonts_.small);
  ellipsize(labels.instruction, 2 * fonts_.small->line_height);
  labels.file = text({}, 346, y + 67, 546, fonts_.small, kMuted);
  ellipsize(labels.file, fonts_.small->line_height);
  labels.metrics = text({}, 346, y + 97, 546, fonts_.small, kMuted);
  ellipsize(labels.metrics, fonts_.small->line_height);
  auto* action = button({912, y + 36, 300, 64}, {}, {Kind::Transfer, static_cast<std::size_t>(mode)});
  lv_obj_set_style_bg_color(action, kPaper, 0);
  labels.action = lv_obj_get_child(action, 0);
}

void LvglHome::Screen::update_transfer_labels() {
  if (!mtp_labels_.state) return;
  auto update = [this](TransferLabels& labels, const TransferService::ServiceStatus& status,
                       std::string_view name, bool mtp) {
    const char* state = "transfer.off";
    if (status.active) {
      if (!status.running) state = "transfer.stopped";
      else state = status.connected ? "transfer.connected" : "transfer.waiting";
    }
    auto state_text = tr(state);
    if (status.connected && !status.peer.empty()) state_text += "  " + status.peer;
    set_text(labels.state, state_text);
    std::string instruction;
    if (mtp && status.error.starts_with("delete-probe")) instruction = tr("transfer.probe_protected");
    else if (mtp && status.error.starts_with("delete-hidden")) instruction = tr("transfer.hidden_entry");
    else if (mtp && status.error.starts_with("delete-nonempty")) instruction = tr("transfer.nonempty");
    else if (!status.error.empty()) instruction = tr("transfer.error_short") + "  " + status.error;
    else if (!mtp && !transfer_status_.ftp_address.empty()) {
      instruction = transfer_status_.ftp_address + "\n" + tr("transfer.anonymous");
    } else {
      instruction = tr(mtp ? "transfer.mtp_hint" : "transfer.ftp_hint");
    }
    set_text(labels.instruction, instruction);
    set_text(labels.file, status.file.empty() ? std::string{} : tr("transfer.file") + "  " + status.file);
    const std::string metrics = status.active
        ? format_bytes(static_cast<std::uint64_t>(std::max(0.0, status.bytes_per_second))) + "/s   " +
          tr("transfer.received") + "  " + format_bytes(status.bytes) + "  /  " +
          std::to_string(status.files) + " " + tr("transfer.files")
        : std::string{};
    set_text(labels.metrics, metrics);
    set_text(labels.action, tr(status.active ? "transfer.stop" : "transfer.start") + " " + tr(name));
  };
  update(mtp_labels_, transfer_status_.mtp, "transfer.mtp", true);
  update(ftp_labels_, transfer_status_.ftp, "home.wifi_ftp", false);
}

void LvglHome::Screen::toggle_transfer(TransferService::Mode mode) {
  if (transfer_.active(mode)) {
    transfer_.stop(mode);
    scan_archives();
    refresh_library(false, current_focus());
  } else {
    if (installer_.status().result == ZipResult::Installing) {
      notice(tr("zip.busy"));
      return;
    }
    if (auto error = transfer_.start(mode, ctx_.sd_path()); !error.empty()) {
      notice(tr("transfer.error") + "\n\n" + error);
      return;
    }
  }
  next_poll_ = {};
}

void LvglHome::Screen::draw_archives() {
  draw_zip_status();
  if (install_status_.result == ZipResult::Installing) return;

  if (archives_.empty() && install_status_.result == ZipResult::Idle) {
    auto* empty = text(tr("zip.no_pending"), kMargin, 286, kContentWidth, fonts_.heading);
    lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
    button({462, 382, 356, 60}, "X  " + tr("actions.rescan"), {Kind::Refresh});
  }
  const auto first = archive_selection_ / kRowsPerPage * kRowsPerPage;
  const auto end = std::min(first + kRowsPerPage, archives_.size());
  for (std::size_t i = first; i < end; ++i) {
    const auto& archive = archives_[i];
    const int y = kRowTop + static_cast<int>(i - first) * kRowPitch;
    const auto display = archive.folder_hint.empty() ? archive.name : archive.name + "   /   " + archive.folder_hint;
    auto* row = button({kMargin, y, kContentWidth, 52}, display, {Kind::Archive, i}, false, false, true, 164);
    const auto state = describe_archive_state(i18n_, archive);
    lv_obj_align(label(row, state, fonts_.small, archive.installed ? kAccent : kMuted), LV_ALIGN_RIGHT_MID, -22, 0);
  }
  draw_pages(archives_.size(), first, Kind::ArchivePage);
}

void LvglHome::Screen::draw_zip_status() {
  const auto result = install_status_.result;
  if (result == ZipResult::Idle) {
    text(tr("zip.archives"), kMargin, 117, kContentWidth, fonts_.heading);
    return;
  }
  const auto message = describe_zip_result(i18n_, result);
  if (result == ZipResult::Installing) {
    text(message, kMargin, 174, 350, fonts_.heading);
    block(root_, {390, 164, 1, 337}, kLine);
    auto* archive = text(install_status_.archive, 432, 185, 794, fonts_.body);
    ellipsize(archive, fonts_.body->line_height);
    progress_ = lv_bar_create(root_);
    lv_obj_set_pos(progress_, 432, 253);
    lv_obj_set_size(progress_, 794, 16);
    lv_obj_set_style_bg_color(progress_, kLine, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(progress_, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(progress_, kAccent, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(progress_, LV_OPA_COVER, LV_PART_INDICATOR);
    progress_text_ = text({}, 432, 297, 794, fonts_.body, kMuted);
    progress_file_ = text({}, 432, 405, 794, fonts_.small, kMuted);
    ellipsize(progress_file_, fonts_.small->line_height);
    button({kMargin, 423, 280, 60}, tr("zip.cancel"), {Kind::CancelInstall});
    update_progress();
    return;
  }
  if (result == ZipResult::Installed && install_status_.installed) {
    if (archives_.empty()) {
      auto* status = text(message, kMargin, 205, kContentWidth, fonts_.body, kAccent);
      auto* title = text(install_status_.installed->title, 160, 264, 960, fonts_.heading);
      ellipsize(title, 2 * fonts_.heading->line_height);
      auto* cleanup = text(describe_zip_cleanup(i18n_, install_status_.source_removed), kMargin, 384,
                           kContentWidth, fonts_.body, kMuted);
      for (auto* line : {status, title, cleanup}) lv_obj_set_style_text_align(line, LV_TEXT_ALIGN_CENTER, 0);
      button({411, 471, 458, 66}, tr("zip.open_library"), {Kind::OpenInstalled}, false, true);
      return;
    }
    auto* summary = block(root_, {kMargin, 107, kContentWidth, 67}, kPanel);
    lv_obj_set_style_radius(summary, 6, LV_PART_MAIN);
    text(message, 62, 115, 510, fonts_.small, kAccent);
    ellipsize(text(install_status_.installed->title, 62, 139, 510, fonts_.body), fonts_.body->line_height);
    text(describe_zip_cleanup(i18n_, install_status_.source_removed), 588, 126, 310, fonts_.small, kMuted);
    button({912, 117, 306, 46}, tr("zip.open_library"), {Kind::OpenInstalled}, false, true);
    return;
  }
  if (!install_status_.cleanup_error.empty() || !install_status_.primary_error.empty()) {
    const auto first = install_status_.archive + "  ·  " + install_status_.stage + "  " + install_status_.primary_error +
                       "  " + install_status_.file;
    ellipsize(text(first, kMargin, 110, kContentWidth, fonts_.small), fonts_.small->line_height);
    const auto second = install_status_.cleanup_error.empty() ? message :
        tr("zip.cleanup_failed") + "  " + install_status_.cleanup_error;
    ellipsize(text(second, kMargin, 143, kContentWidth, fonts_.small, kMuted), fonts_.small->line_height);
    return;
  }
  text(message, kMargin, 123, kContentWidth, fonts_.body);
  if (result == ZipResult::IoError && !install_status_.stage.empty()) {
    ellipsize(text(install_status_.stage + "   " + install_status_.file, kMargin, 151, kContentWidth,
                   fonts_.small, kMuted), fonts_.small->line_height);
  }
  if (result == ZipResult::NoSpace) {
    const auto space = install_status_.free_space ? format_bytes(*install_status_.free_space) : tr("zip.unknown_space");
    text(tr("zip.free_space") + "  " + space, kMargin, 151, kContentWidth, fonts_.small, kMuted);
  }
}

void LvglHome::Screen::update_progress() {
  if (!progress_) return;
  const auto& status = install_status_;
  const auto extracted = std::min(status.extracted, status.total);
  const int percent = status.total ? static_cast<int>(100.0 * extracted / status.total) : 0;
  lv_bar_set_value(progress_, percent, LV_ANIM_OFF);
  const auto free_space = status.free_space ? format_bytes(*status.free_space) : tr("zip.unknown_space");
  const auto amount = status.total ? format_bytes(status.extracted) + " / " + format_bytes(status.total)
                                   : tr("zip.preparing");
  set_text(progress_text_, amount + "\n" + tr("zip.free_space") + "  " + free_space);
  set_text(progress_file_, status.file);
}

bool LvglHome::Screen::scan_archives() {
  auto archives = installer_.archives();
  if (install_status_.result == ZipResult::Installing) {
    std::erase_if(archives, [this](const auto& archive) { return archive.name == install_status_.archive; });
  }
  std::stable_partition(archives.begin(), archives.end(), [](const auto& archive) { return archive.pending(); });
  if (archives == archives_) return false;
  const auto previous = archives_.empty() ? std::string{} : archives_[archive_selection_].name;
  const auto same = std::ranges::find(archives, previous, &ZipInstallService::Archive::name);
  archive_selection_ = same != archives.end() ? static_cast<std::size_t>(same - archives.begin())
      : archives.empty() ? 0 : std::min(archive_selection_, archives.size() - 1);
  archives_ = std::move(archives);
  return true;
}

void LvglHome::Screen::poll_services() {
  const auto now = Clock::now();
  if (now < next_poll_) return;
  next_poll_ = now + std::chrono::milliseconds(300);

  auto status = installer_.status();
  const bool result_changed = status.result != install_status_.result || status.archive != install_status_.archive;
  const bool installed = status.library_revision != install_status_.library_revision;
  install_status_ = std::move(status);
  auto transfer = transfer_.status();
  // Coalesce uploads: scanning the SD card and rewriting the library cache
  // every 300 ms competes with the transfer worker during large imports.
  const bool new_files = transfer.mtp.files > transfer_status_.mtp.files || transfer.ftp.files > transfer_status_.ftp.files;
  upload_pending_ = upload_pending_ || new_files;
  const bool busy = new_files || transfer.mtp.in_progress || transfer.mtp.bytes > transfer_status_.mtp.bytes ||
                    transfer.ftp.bytes > transfer_status_.ftp.bytes;
  transfer_status_ = std::move(transfer);
  if (busy) next_transfer_scan_ = now + std::chrono::seconds(1);
  const bool scan_due = (transfer_.any_active() || upload_pending_) && now >= next_transfer_scan_;
  const bool uploaded = scan_due && upload_pending_;
  if (scan_due) next_transfer_scan_ = now + std::chrono::seconds(1);
  const bool archives_changed = (result_changed || installed || scan_due) && scan_archives();
  const bool import_page = state_.page == HomePage::Import || state_.page == HomePage::Archives;
  if (!installed && !uploaded && !(result_changed && import_page) &&
      !(archives_changed && (import_page || state_.page == HomePage::Library))) {
    update_transfer_labels();
    update_progress();
    return;
  }

  auto preferred = current_focus();
  if (preferred && preferred->kind == Kind::Archive) preferred->index = archive_selection_;
  if (state_.page == HomePage::Archives && result_changed) {
    if (install_status_.result == ZipResult::Installing) preferred = Target{Kind::CancelInstall};
    else if (installed && install_status_.installed) preferred = Target{Kind::OpenInstalled};
  }
  if (installed || uploaded) refresh_library(false, preferred);
  else render(preferred);
}

void LvglHome::Screen::select_archive(const ZipInstallService::Archive& archive) {
  if (!archive.installed) {
    if (probe_.valid() || installer_.status().result == ZipResult::Installing) {
      notice(tr("zip.busy"));
      return;
    }
    if (!archive.retry_token.empty()) {
      proposal_ = {};
      confirm_install(archive);
      return;
    }
    naming_archive_ = archive;
    cancel_probe_.store(false);
    try {
      probe_ = std::async(std::launch::async, [this, name = archive.name] {
        return installer_.propose(name, cancel_probe_);
      });
      notice(tr("zip.read_title"));
    } catch (const std::system_error&) {
      notice(tr("zip.io_error"));
    }
    return;
  }
  show_choices({archive.installed->title, {tr("zip.open_library"), tr("zip.remove_source")}, 0,
                [this, name = archive.name, id = archive.installed->id](std::size_t index) {
                  if (index == 0) show_installed(id);
                  else confirm_remove_archive(name);
                }});
}

void LvglHome::Screen::set_install_folder(std::string name) {
  if (!naming_archive_ || !dialog_ || !dialog_->editable) return;
  auto folder = installer_.unique_folder(name);
  if (folder.empty()) {
    dismiss_overlay();
    show_dialog({tr("zip.rename"), tr("zip.invalid_folder"), tr("zip.rename"), [this] {
      confirm_install(*naming_archive_);
      request_ = {HomeAction::InstallFolder, std::nullopt, proposal_.folder};
    }});
    return;
  }
  proposal_.copy = proposal_.copy || folder != name;
  proposal_.folder = std::move(folder);
  dismiss_overlay();
  confirm_install(*naming_archive_);
}

void LvglHome::Screen::confirm_install(ZipInstallService::Archive archive) {
  if (installer_.status().result == ZipResult::Installing) {
    notice(tr("zip.busy"));
    return;
  }
  const bool retry = !archive.retry_token.empty();
  const bool separate = archive.name_conflict || proposal_.copy;
  std::string message;
  if (retry) {
    message = archive.name;
    if (!archive.separate_folder.empty()) message += "  →  " + archive.separate_folder;
    message += "\n\n" + tr("zip.retry_warning");
  } else {
    message = tr(separate ? "zip.separate_warning" : "zip.cleanup_after_install");
  }
  const bool stop_transfer = transfer_.any_active();
  if (stop_transfer) message += "\n" + tr("zip.stop_transfer");
  const auto action = retry ? "zip.retry" : separate ? "zip.separate" : stop_transfer ? "zip.stop_and_install" : "zip.install";
  show_dialog({tr(retry ? "zip.retry_title" : "zip.confirm_install"), std::move(message), tr(action),
               [this, archive = std::move(archive), proposal = proposal_] { start_install(archive, proposal); }, retry, !retry});
}

void LvglHome::Screen::start_install(const ZipInstallService::Archive& selected, ZipInstallService::Proposal proposal) {
  transfer_.stop_all();
  scan_archives();
  const auto entry = std::ranges::find(archives_, selected.name, &ZipInstallService::Archive::name);
  using Mode = ZipInstallService::Mode;
  const bool retry = !selected.retry_token.empty();
  if (transfer_.any_active() || entry == archives_.end() || entry->installed ||
      (retry && *entry != selected) || (!retry && !installer_.unchanged(selected.name, proposal.source_stamp))) {
    notice(tr("zip.not_pending"));
    return;
  }
  if (!retry && !installer_.available_folder(proposal.folder)) {
    // A newly occupied path must be shown again before it is accepted.
    proposal.folder = installer_.unique_folder(proposal.folder);
    if (proposal.folder.empty()) { notice(tr("zip.invalid_folder")); return; }
    proposal.copy = true;
    proposal_ = proposal;
    naming_archive_ = *entry;
    confirm_install(*entry);
    return;
  }
  const auto mode = retry ? (selected.separate_folder.empty() ? Mode::Retry : Mode::RetrySeparate)
                          : (selected.name_conflict || proposal.copy ? Mode::Separate : Mode::Normal);
  if (!installer_.start(selected.name, mode, selected.retry_token, retry ? selected.separate_folder : proposal.folder))
    notice(tr("zip.io_error"));
  next_poll_ = {};
}

void LvglHome::Screen::confirm_remove_archive(std::string archive) {
  if (transfer_.any_active()) {
    notice(tr("zip.stop_to_remove"));
    return;
  }
  auto message = archive + "\n\n" + tr("zip.confirm_remove");
  show_dialog({tr("zip.remove_source"), std::move(message), tr("zip.remove_source"),
               [this, archive = std::move(archive)] {
                 const bool removed = !transfer_.any_active() && installer_.remove_installed_archive(archive);
                 if (removed) install_status_ = installer_.status();
                 scan_archives();
                 auto preferred = current_focus();
                 if (preferred && preferred->kind == Kind::Archive) preferred->index = archive_selection_;
                 render(preferred);
                 notice(tr(removed ? "zip.removed" : "zip.remove_failed"));
               }});
}

void LvglHome::Screen::show_installed(std::string id) {
  state_.selected_id = std::move(id);
  state_.engine = EngineKind::Unknown;
  state_.collection = HomeCollection::All;
  state_.page = HomePage::Library;
  refresh_library();
}

}  // namespace nxrpg::launcher::views
