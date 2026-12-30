#pragma once
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "jsc_mvz/image_decoder.hpp"
#include "jsc_values.hpp"
#include "webgl_constants.hpp"
namespace nxrpg::jsc_mvz {
// All calls, including deletion, run on the owner of the current GLES context.
class WebGL {
  struct Texture {
    std::weak_ptr<int> owner;
    uint64_t revision = 0;
    int w = 0, h = 0;
    bool flip = false, premul = false;
  };
  std::unordered_map<GLuint, Texture> textures;
  std::unordered_set<GLuint> Buffer, TextureIds, Framebuffer, Renderbuffer,
      VertexArray, Program, Shader;
  std::vector<uint8_t> scratch;
  bool flip = false, premul = false;
  GLenum colorSpace = 0x9244;
  GLenum error = 0;

 public:
  bool active = false, drew = false;
  ~WebGL();
  jsc::Value call(const jsc::Args&, std::string_view);
  jsc::Value image(const jsc::Args&, bool, const DecodedImage&,
                   std::weak_ptr<int>, uint64_t, bool, SkIRect, uint64_t);
};
}  // namespace nxrpg::jsc_mvz
