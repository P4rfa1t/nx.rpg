#include "jsc_mvz/gfx_backend.hpp"

#include <algorithm>
#include <unordered_map>

#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
#ifndef EGL_NO_X11
#define EGL_NO_X11 1
#endif
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <switch.h>
#endif

namespace nxrpg::jsc_mvz {

#if defined(__SWITCH__) || defined(NINTENDO_SWITCH)
namespace {

std::size_t bytes_per_pixel(PixelFormat fmt) noexcept {
  switch (fmt) {
    case PixelFormat::R8Unorm:
      return 1;
    case PixelFormat::Rgba8Unorm:
    case PixelFormat::Bgra8Unorm:
    default:
      return 4;
  }
}

GLenum gl_internal_format(PixelFormat fmt) noexcept {
  switch (fmt) {
    case PixelFormat::R8Unorm:
      return GL_R8;
    case PixelFormat::Rgba8Unorm:
    case PixelFormat::Bgra8Unorm:
    default:
      return GL_RGBA8;
  }
}

GLenum gl_pixel_format(PixelFormat fmt) noexcept {
  switch (fmt) {
    case PixelFormat::R8Unorm:
      return GL_RED;
    case PixelFormat::Rgba8Unorm:
    case PixelFormat::Bgra8Unorm:
    default:
      return GL_RGBA;
  }
}

class Gles3GfxBackend final : public IGfxBackend {
 public:
  explicit Gles3GfxBackend(void* native_window) : native_window_(native_window) {}

  ~Gles3GfxBackend() override { shutdown(); }

  GfxBackendKind kind() const noexcept override { return GfxBackendKind::Gles3; }
  std::string_view name() const noexcept override { return "gles3"; }

  bool initialize(std::uint32_t width, std::uint32_t height, bool vsync) override {
    if (initialized_) return true;
    if (width == 0 || height == 0) return false;

    NWindow* win = native_window_ ? static_cast<NWindow*>(native_window_) : nwindowGetDefault();
    if (!win) return false;
    nwindowSetDimensions(win, width, height);

    display_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (display_ == EGL_NO_DISPLAY) return false;
    if (!eglInitialize(display_, nullptr, nullptr)) {
      shutdown();
      return false;
    }
    if (!eglBindAPI(EGL_OPENGL_ES_API)) {
      shutdown();
      return false;
    }

    static constexpr EGLint kFramebufferAttrs[] = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 24,
        EGL_STENCIL_SIZE, 8,
        EGL_NONE,
    };

    EGLConfig config = nullptr;
    EGLint num_configs = 0;
    if (!eglChooseConfig(display_, kFramebufferAttrs, &config, 1, &num_configs) || num_configs <= 0) {
      shutdown();
      return false;
    }

    surface_ = eglCreateWindowSurface(display_, config, reinterpret_cast<EGLNativeWindowType>(win), nullptr);
    if (surface_ == EGL_NO_SURFACE) {
      shutdown();
      return false;
    }

    static constexpr EGLint kContextAttrs[] = {
        EGL_CONTEXT_CLIENT_VERSION, 3,
        EGL_NONE,
    };
    context_ = eglCreateContext(display_, config, EGL_NO_CONTEXT, kContextAttrs);
    if (context_ == EGL_NO_CONTEXT) {
      shutdown();
      return false;
    }

    if (!eglMakeCurrent(display_, surface_, surface_, context_)) {
      shutdown();
      return false;
    }

    eglSwapInterval(display_, vsync ? 1 : 0);
    width_ = width;
    height_ = height;
    init_blit_pipeline();
    initialized_ = true;
    return true;
  }

  void shutdown() override {
    if (display_ != EGL_NO_DISPLAY) {
      if (context_ != EGL_NO_CONTEXT && surface_ != EGL_NO_SURFACE) {
        eglMakeCurrent(display_, surface_, surface_, context_);
        if (blit_vao_ != 0) {
          glDeleteVertexArrays(1, &blit_vao_);
          blit_vao_ = 0;
        }
        if (blit_program_ != 0) {
          glDeleteProgram(blit_program_);
          blit_program_ = 0;
        }
        for (const auto& [id, entry] : textures_) {
          (void)id;
          if (entry.gl_tex != 0) {
            glDeleteTextures(1, &entry.gl_tex);
          }
        }
      }
      textures_.clear();
      eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
      if (context_ != EGL_NO_CONTEXT) {
        eglDestroyContext(display_, context_);
        context_ = EGL_NO_CONTEXT;
      }
      if (surface_ != EGL_NO_SURFACE) {
        eglDestroySurface(display_, surface_);
        surface_ = EGL_NO_SURFACE;
      }
      eglTerminate(display_);
      display_ = EGL_NO_DISPLAY;
    }
    stats_.active_textures = 0;
    stats_.estimated_gpu_bytes = 0;
    initialized_ = false;
  }

  std::uint64_t create_texture(const TextureDesc& desc) override {
    if (!initialized_ || desc.width == 0 || desc.height == 0) return 0;

    GLuint gl_tex = 0;
    glGenTextures(1, &gl_tex);
    if (gl_tex == 0) return 0;

    glBindTexture(GL_TEXTURE_2D, gl_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexStorage2D(GL_TEXTURE_2D, 1, gl_internal_format(desc.format),
                   static_cast<GLsizei>(desc.width), static_cast<GLsizei>(desc.height));
    glBindTexture(GL_TEXTURE_2D, 0);

    const std::uint64_t id = next_texture_id_++;
    const std::size_t gpu_bytes =
        static_cast<std::size_t>(desc.width) * desc.height * bytes_per_pixel(desc.format);
    textures_.emplace(id, TextureEntry{desc, gl_tex, gpu_bytes, 0});
    stats_.active_textures = textures_.size();
    stats_.estimated_gpu_bytes += gpu_bytes;
    return id;
  }

  bool upload_texture(const TextureUploadRequest& req) override {
    if (!initialized_ || !req.pixels || req.byte_size == 0) return false;
    auto it = textures_.find(req.texture_id);
    if (it == textures_.end()) return false;
    auto& entry = it->second;

    if (req.source_serial != 0 && entry.last_serial == req.source_serial) {
      ++stats_.skipped_static_uploads;
      stats_.skipped_bytes += req.byte_size;
      return true;
    }

    const std::size_t bpp = bytes_per_pixel(entry.desc.format);
    const std::uint32_t row_pixels =
        (req.stride_bytes >= bpp) ? static_cast<std::uint32_t>(req.stride_bytes / bpp) : entry.desc.width;

    const bool has_sub_rect = !req.dirty.empty() &&
                              req.dirty.x < entry.desc.width &&
                              req.dirty.y < entry.desc.height;
    const std::uint32_t ux = has_sub_rect ? req.dirty.x : 0;
    const std::uint32_t uy = has_sub_rect ? req.dirty.y : 0;
    const std::uint32_t uw = has_sub_rect ? std::min(req.dirty.width, entry.desc.width - ux) : entry.desc.width;
    const std::uint32_t uh = has_sub_rect ? std::min(req.dirty.height, entry.desc.height - uy) : entry.desc.height;

    glBindTexture(GL_TEXTURE_2D, entry.gl_tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, (bpp == 1) ? 1 : 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, static_cast<GLint>(row_pixels));
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, static_cast<GLint>(ux));
    glPixelStorei(GL_UNPACK_SKIP_ROWS, static_cast<GLint>(uy));

    glTexSubImage2D(GL_TEXTURE_2D,
                    0,
                    static_cast<GLint>(ux),
                    static_cast<GLint>(uy),
                    static_cast<GLsizei>(uw),
                    static_cast<GLsizei>(uh),
                    gl_pixel_format(entry.desc.format),
                    GL_UNSIGNED_BYTE,
                    req.pixels);

    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glBindTexture(GL_TEXTURE_2D, 0);

    entry.last_serial = req.source_serial;
    ++stats_.uploads;
    if (has_sub_rect && (ux != 0 || uy != 0 || uw < entry.desc.width || uh < entry.desc.height)) {
      ++stats_.dirty_sub_uploads;
    }
    stats_.uploaded_bytes += static_cast<std::size_t>(uw) * uh * bpp;
    return true;
  }

  bool blit_texture_to_screen(std::uint64_t texture_id) override {
    if (!initialized_ || blit_program_ == 0 || blit_vao_ == 0) return false;
    auto it = textures_.find(texture_id);
    if (it == textures_.end() || it->second.gl_tex == 0) return false;
    glUseProgram(blit_program_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, it->second.gl_tex);
    glUniform1i(blit_tex_loc_, 0);
    glBindVertexArray(blit_vao_);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);
    return true;
  }

  void destroy_texture(std::uint64_t texture_id) override {
    auto it = textures_.find(texture_id);
    if (it == textures_.end()) return;
    if (initialized_ && it->second.gl_tex != 0) {
      glDeleteTextures(1, &it->second.gl_tex);
    }
    stats_.estimated_gpu_bytes -= it->second.gpu_bytes;
    textures_.erase(it);
    stats_.active_textures = textures_.size();
  }

  void begin_frame() override {
    if (!initialized_) return;
    glViewport(0, 0, static_cast<GLsizei>(width_), static_cast<GLsizei>(height_));
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
  }

  bool present() override {
    if (!initialized_) return false;
    if (!eglSwapBuffers(display_, surface_)) return false;
    ++stats_.presents;
    return true;
  }

  GfxFrameStats stats() const noexcept override { return stats_; }

 private:
  void init_blit_pipeline() {
    static constexpr const char* kVertSrc =
        "#version 300 es\n"
        "out vec2 vUv;\n"
        "void main() {\n"
        "  const vec2 pos[4] = vec2[4](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(-1.0, 1.0), vec2(1.0, 1.0));\n"
        "  const vec2 uv[4]  = vec2[4](vec2(0.0, 1.0), vec2(1.0, 1.0), vec2(0.0, 0.0), vec2(1.0, 0.0));\n"
        "  vUv = uv[gl_VertexID];\n"
        "  gl_Position = vec4(pos[gl_VertexID], 0.0, 1.0);\n"
        "}\n";
    static constexpr const char* kFragSrc =
        "#version 300 es\n"
        "precision mediump float;\n"
        "in vec2 vUv;\n"
        "uniform sampler2D uTex;\n"
        "out vec4 oColor;\n"
        "void main() { oColor = texture(uTex, vUv); }\n";

    auto compile = [](GLenum type, const char* src) -> GLuint {
      GLuint s = glCreateShader(type);
      glShaderSource(s, 1, &src, nullptr);
      glCompileShader(s);
      GLint ok = 0;
      glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
      if (!ok) {
        glDeleteShader(s);
        return 0;
      }
      return s;
    };

    GLuint vs = compile(GL_VERTEX_SHADER, kVertSrc);
    GLuint fs = compile(GL_FRAGMENT_SHADER, kFragSrc);
    if (!vs || !fs) {
      if (vs) glDeleteShader(vs);
      if (fs) glDeleteShader(fs);
      return;
    }
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint linked = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &linked);
    if (!linked) {
      glDeleteProgram(prog);
      return;
    }
    blit_program_ = prog;
    blit_tex_loc_ = glGetUniformLocation(prog, "uTex");
    glGenVertexArrays(1, &blit_vao_);
  }

  struct TextureEntry {
    TextureDesc desc;
    GLuint gl_tex = 0;
    std::size_t gpu_bytes = 0;
    std::uint64_t last_serial = 0;
  };

  void* native_window_ = nullptr;
  EGLDisplay display_ = EGL_NO_DISPLAY;
  EGLSurface surface_ = EGL_NO_SURFACE;
  EGLContext context_ = EGL_NO_CONTEXT;
  GLuint blit_program_ = 0;
  GLuint blit_vao_ = 0;
  GLint blit_tex_loc_ = -1;
  bool initialized_ = false;
  std::uint32_t width_ = 0;
  std::uint32_t height_ = 0;
  std::uint64_t next_texture_id_ = 1;
  std::unordered_map<std::uint64_t, TextureEntry> textures_;
  GfxFrameStats stats_{};
};

}  // namespace

std::unique_ptr<IGfxBackend> create_gles3_gfx_backend(void* native_window) {
  return std::make_unique<Gles3GfxBackend>(native_window);
}
#else
std::unique_ptr<IGfxBackend> create_gles3_gfx_backend(void* /*native_window*/) {
  return nullptr;
}
#endif

}  // namespace nxrpg::jsc_mvz
