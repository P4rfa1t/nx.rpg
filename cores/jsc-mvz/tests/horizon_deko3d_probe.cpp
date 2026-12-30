#include "jsc_mvz/deko3d_backend.hpp"
#include <cstdio>
#include <switch.h>
#include <vector>
using namespace nxrpg::jsc_mvz;
int main() {
  if (R_FAILED(romfsInit()))
    return 4;
  auto gfx = create_deko3d_gfx_backend(nwindowGetDefault());
  if (!gfx->initialize(1280, 720, true))
    return 1;
  TextureDesc desc{256, 256, PixelFormat::Rgba8Unorm, false};
  auto id = gfx->create_texture(desc);
  std::vector<unsigned char> pixels(256 * 256 * 4);
  for (unsigned y = 0; y < 256; ++y)
    for (unsigned x = 0; x < 256; ++x) {
      auto i = (y * 256 + x) * 4;
      pixels[i] = x;
      pixels[i + 1] = y;
      pixels[i + 2] = ((x / 32 + y / 32) & 1) ? 255 : 0;
      pixels[i + 3] = 255;
    }
  TextureUploadRequest upload{};
  upload.texture_id = id;
  upload.pixels = pixels.data();
  upload.byte_size = pixels.size();
  upload.stride_bytes = 256 * 4;
  upload.source_serial = 1;
  if (!id || !gfx->upload_texture(upload) || !gfx->upload_texture(upload))
    return 2;
  auto temporary = gfx->create_texture(desc);
  if (!temporary)
    return 5;
  gfx->destroy_texture(temporary);
  temporary = gfx->create_texture(desc);
  if (!temporary)
    return 6;
  gfx->destroy_texture(temporary);
  auto s = gfx->stats();
  if (s.active_textures != 1 || s.uploads != 1 || s.skipped_static_uploads != 1)
    return 7;
  padConfigureInput(1, HidNpadStyleSet_NpadStandard);
  PadState pad;
  padInitializeDefault(&pad);
  while (appletMainLoop()) {
    padUpdate(&pad);
    if (padGetButtonsDown(&pad) & HidNpadButton_Plus)
      break;
    gfx->begin_frame();
    if (!gfx->blit_texture_to_screen(id) || !gfx->present())
      return 3;
  }
  gfx->destroy_texture(id);
  gfx->shutdown();
  romfsExit();
  return 0;
}
