#pragma once

#include <filesystem>
#include <memory>

#include "launcher/app.hpp"
#include "launcher/services/i18n_service.hpp"
#include "launcher/services/transfer_service.hpp"
#include "launcher/services/zip_install_service.hpp"

#ifdef NXRPG_HAS_BOREALIS
#include <borealis.hpp>
#endif

namespace nxrpg::launcher::views {

/// Primary Borealis `brls::AppletFrame` wrapping a `brls::TabFrame` hosting:
/// 1. All Games (`GameGridTab`)
/// 2. Title Search and Recently Played (`GameGridTab`)
/// 3. File Transfer (`TransferTab`, Switch only)
/// 4. Global Settings (`config/global.json`)
#ifdef NXRPG_HAS_BOREALIS
struct GameGridFilterState;

brls::View* create_global_settings(std::filesystem::path sd_root, std::shared_ptr<I18nService> i18n);

class RootFrame : public brls::AppletFrame {
 public:
  RootFrame(BootContext ctx, std::shared_ptr<I18nService> i18n,
            std::shared_ptr<TransferService> transfer);
  ~RootFrame() override = default;

 private:
  BootContext ctx_;
  std::shared_ptr<I18nService> i18n_;
  std::shared_ptr<TransferService> transfer_;
  std::shared_ptr<ZipInstallService> zip_install_;
  std::shared_ptr<GameGridFilterState> library_filters_;
  std::shared_ptr<GameGridFilterState> recent_filters_;
  brls::TabFrame* tab_frame_ = nullptr;
};
#else
class RootFrame {
 public:
  RootFrame() = default;
};
#endif

}  // namespace nxrpg::launcher::views
