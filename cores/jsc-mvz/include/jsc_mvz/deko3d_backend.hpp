#pragma once
#include "jsc_mvz/gfx_backend.hpp"

namespace nxrpg::jsc_mvz {
// Switch-only experimental backend. native_window must outlive the backend.
// This does not implement the GLES/WebGL API.
[[nodiscard]] std::unique_ptr<IGfxBackend> create_deko3d_gfx_backend(void* native_window);
}
