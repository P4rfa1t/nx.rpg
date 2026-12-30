#pragma once
#include "jsc_mvz/jsc_canvas.hpp"
#include <JavaScriptCore/JavaScript.h>
namespace nxrpg::jsc_mvz {
class CanvasBindings {
 public:
  virtual ~CanvasBindings() = default;
  virtual void pump() = 0;
  virtual size_t reserve_used() const = 0;
  virtual std::string diagnostics() = 0;
  virtual bool flush() = 0;
};
std::unique_ptr<CanvasBindings> install_canvas(JSGlobalContextRef, JscCanvasServices);
}  // namespace nxrpg::jsc_mvz
