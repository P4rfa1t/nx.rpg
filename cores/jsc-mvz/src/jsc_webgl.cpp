#include "jsc_webgl.hpp"

#include <algorithm>
#include <cstring>
#include <type_traits>
namespace nxrpg::jsc_mvz {
using namespace jsc;
using namespace webgl;
namespace {
GLint integer(GLenum p) {
  GLint v = 0;
  glGetIntegerv(p, &v);
  return v;
}
// Never pass a JS pointer to GL with a pixel buffer or unchecked stride bound.
size_t pixelSize(GLenum f, GLenum t) {
  if (t == GL_UNSIGNED_SHORT_5_6_5 || t == GL_UNSIGNED_SHORT_4_4_4_4 ||
      t == GL_UNSIGNED_SHORT_5_5_5_1)
    return 2;
  int channels = f == GL_RGBA                                        ? 4
                 : f == GL_RGB                                       ? 3
                 : f == GL_RG || f == GL_LUMINANCE_ALPHA             ? 2
                 : f == GL_RED || f == GL_ALPHA || f == GL_LUMINANCE ? 1
                                                                     : 0;
  int size = t == GL_UNSIGNED_BYTE ? 1
             : t == GL_FLOAT       ? 4
             : t == GL_HALF_FLOAT  ? 2
                                   : 0;
  if (!size || !channels) throw Error("Unsupported pixel layout");
  return channels * size;
}
void checkLayout(bool pack, int width, int height, size_t bpp, size_t len) {
  if (width < 0 || height < 0 || width > 16384 || height > 16384)
    throw Error("Invalid pixel extent");
  if (integer(pack ? GL_PIXEL_PACK_BUFFER_BINDING
                   : GL_PIXEL_UNPACK_BUFFER_BINDING))
    throw Error("PBO unsupported");
  auto row = integer(pack ? GL_PACK_ROW_LENGTH : GL_UNPACK_ROW_LENGTH);
  auto skipX = integer(pack ? GL_PACK_SKIP_PIXELS : GL_UNPACK_SKIP_PIXELS);
  auto skipY = integer(pack ? GL_PACK_SKIP_ROWS : GL_UNPACK_SKIP_ROWS);
  auto align = integer(pack ? GL_PACK_ALIGNMENT : GL_UNPACK_ALIGNMENT);
  if (!width || !height) return;
  if (row > 16384 || skipX > 16384 || skipY > 16384 || !align)
    throw Error("Invalid pixel stride");
  size_t stride = ((row ? row : width) * bpp + align - 1) / align * align;
  if ((skipY + height - 1) * stride + (skipX + width) * bpp > len)
    throw Error("Short pixel view");
}
double scalar(const Args& a, int i) {
  auto v = a[i];
  if (JSValueIsBoolean(a.c, v)) return JSValueToBoolean(a.c, v);
  if (!JSValueIsNumber(a.c, v)) throw Error("Expected GL number");
  auto n = JSValueToNumber(a.c, v, nullptr);
  if (!std::isfinite(n) || n < -2147483648. || n > 4294967295.)
    throw Error("GL argument out of range");
  return n;
}
template <typename T>
T convert(double v) {
  if constexpr (std::is_integral_v<T>)
    return static_cast<T>(static_cast<int64_t>(v));
  else
    return static_cast<T>(v);
}
template <class R, class... P, size_t... I>
Value invoke(const Args& a, R (*fn)(P...), std::index_sequence<I...>) {
  if constexpr (std::is_void_v<R>) {
    fn(convert<P>(scalar(a, I))...);
    return JSValueMakeUndefined(a.c);
  } else {
    auto v = fn(convert<P>(scalar(a, I))...);
    if constexpr (std::is_same_v<R, GLboolean>)
      return JSValueMakeBoolean(a.c, v);
    else
      return JSValueMakeNumber(a.c, v);
  }
}
template <class R, class... P>
Value invoke(const Args& a, R (*fn)(P...)) {
  return invoke(a, fn, std::index_sequence_for<P...>{});
}
Value parameter(Context c, GLenum p) {
  if (p == GL_VERSION || p == GL_RENDERER || p == GL_VENDOR ||
      p == GL_SHADING_LANGUAGE_VERSION) {
    auto s = glGetString(p);
    return s ? str(c, reinterpret_cast<const char*>(s)) : JSValueMakeNull(c);
  }
  if (p == GL_COMPRESSED_TEXTURE_FORMATS || p == GL_SHADER_BINARY_FORMATS ||
      p == GL_PROGRAM_BINARY_FORMATS)
    return JSObjectMakeArray(c, 0, nullptr, nullptr);
  bool boolean = p == GL_COLOR_WRITEMASK || p == GL_DEPTH_WRITEMASK ||
                 p == GL_BLEND || p == GL_CULL_FACE || p == GL_SCISSOR_TEST ||
                 p == GL_DEPTH_TEST || p == GL_STENCIL_TEST || p == GL_DITHER ||
                 p == GL_POLYGON_OFFSET_FILL || p == GL_SAMPLE_COVERAGE ||
                 p == GL_SAMPLE_ALPHA_TO_COVERAGE;
  bool floating = p == GL_COLOR_CLEAR_VALUE || p == GL_BLEND_COLOR ||
                  p == GL_DEPTH_RANGE || p == GL_DEPTH_CLEAR_VALUE ||
                  p == GL_LINE_WIDTH || p == GL_ALIASED_LINE_WIDTH_RANGE ||
                  p == GL_ALIASED_POINT_SIZE_RANGE;
  int count =
      (p == GL_VIEWPORT || p == GL_SCISSOR_BOX || p == GL_COLOR_WRITEMASK ||
       p == GL_COLOR_CLEAR_VALUE || p == GL_BLEND_COLOR)
          ? 4
      : (p == GL_DEPTH_RANGE || p == GL_MAX_VIEWPORT_DIMS ||
         p == GL_ALIASED_LINE_WIDTH_RANGE || p == GL_ALIASED_POINT_SIZE_RANGE)
          ? 2
          : 1;
  GLint iv[16]{};
  GLfloat fv[16]{};
  GLboolean bv[16]{};
  Value result[4];
  if (boolean)
    glGetBooleanv(p, bv);
  else if (floating)
    glGetFloatv(p, fv);
  else
    glGetIntegerv(p, iv);
  for (int i = 0; i < count; i++)
    result[i] = boolean ? JSValueMakeBoolean(c, bv[i])
                        : JSValueMakeNumber(
                              c, floating ? double(fv[i]) : double(iv[i]));
  return count == 1 ? result[0] : JSObjectMakeArray(c, count, result, nullptr);
}
}  // namespace
WebGL::~WebGL() {
  if (!active) return;
  glUseProgram(0);
  for (auto id : Program) glDeleteProgram(id);
  for (auto id : Shader) glDeleteShader(id);
  for (auto id : TextureIds) glDeleteTextures(1, &id);
  for (auto id : Framebuffer) glDeleteFramebuffers(1, &id);
  for (auto id : Renderbuffer) glDeleteRenderbuffers(1, &id);
  for (auto id : VertexArray) glDeleteVertexArrays(1, &id);
  for (auto id : Buffer) glDeleteBuffers(1, &id);
}
Value WebGL::call(const Args& a, std::string_view op) {
  auto c = a.c;
  auto num = [&](double n) { return JSValueMakeNumber(c, n); };
  auto boolean = [&](bool b) { return JSValueMakeBoolean(c, b); };
  auto undef = JSValueMakeUndefined(c);
  if (op == "constants") {
    auto o = JSObjectMake(c, nullptr, nullptr);
    for (auto& k : kConsts) set(c, o, k.name, num(k.value));
    return o;
  }
  if (op == "activate") {
    active = glGetString(GL_VERSION) != nullptr;
    return boolean(active);
  }
  if (!active) throw Error("No current GLES3 context");
  auto n = [&](size_t i) { return convert<int>(scalar(a, i)); };
  if (op == "getError")
    return num(error ? std::exchange(error, 0u) : glGetError());
  if (op == "getInternalformatParameter") {
    const auto target = n(0), format = n(1), property = n(2);
    if (target != GL_RENDERBUFFER || property != GL_SAMPLES) {
      if (!error) error = GL_INVALID_ENUM;
      return JSValueMakeNull(c);
    }
    GLint count = 0;
    glGetInternalformativ(target, format, GL_NUM_SAMPLE_COUNTS, 1, &count);
    if (count < 0 || count > 256) throw Error("Invalid sample count");
    std::vector<GLint> samples(count);
    if (count) glGetInternalformativ(target, format, GL_SAMPLES, count, samples.data());
    std::vector<Value> values;
    for (auto sample : samples) values.push_back(num(sample));
    return JSObjectMakeArray(c, values.size(), values.data(), nullptr);
  }
  if (op == "getParameter") {
    auto p = n(0);
    if (p == kUnpackFlipYWebGL) return boolean(flip);
    if (p == kUnpackPremultiplyAlphaWebGL) return boolean(premul);
    if (p == kUnpackColorspaceConversionWebGL) return num(colorSpace);
    return parameter(c, p);
  }
  if (op == "pixelStorei") {
    auto p = n(0), v = n(1);
    if (p == kUnpackFlipYWebGL)
      flip = v;
    else if (p == kUnpackPremultiplyAlphaWebGL)
      premul = v;
    else if (p == kUnpackColorspaceConversionWebGL)
      colorSpace = v;
    else
      glPixelStorei(p, v);
    return undef;
  }
  if (op == "getShaderPrecisionFormat") {
    GLint range[2]{}, precision = 0;
    glGetShaderPrecisionFormat(n(0), n(1), range, &precision);
    auto o = JSObjectMake(c, nullptr, nullptr);
    set(c, o, "rangeMin", num(range[0]));
    set(c, o, "rangeMax", num(range[1]));
    set(c, o, "precision", num(precision));
    return o;
  }
  if (op == "getTexParameter" || op == "getBufferParameter") {
    GLint v[4]{};
    if (op == "getTexParameter")
      glGetTexParameteriv(n(0), n(1), v);
    else
      glGetBufferParameteriv(n(0), n(1), v);
    return num(v[0]);
  }
  if (op == "shaderSource") {
    auto s = a.s(1);
    const auto* data = s.c_str();
    glShaderSource(n(0), 1, &data, nullptr);
    return undef;
  }
  if (op == "getShaderInfoLog" || op == "getProgramInfoLog") {
    bool shader = op == "getShaderInfoLog";
    int id = n(0), len = 0;
    (shader ? glGetShaderiv : glGetProgramiv)(id, GL_INFO_LOG_LENGTH, &len);
    std::vector<char> buf(std::max(1, len));
    if (len)
      (shader ? glGetShaderInfoLog : glGetProgramInfoLog)(id, len, nullptr,
                                                          buf.data());
    return str(c, buf.data());
  }
  if (op == "getShaderParameter" || op == "getProgramParameter") {
    GLint v[4]{};
    auto p = n(1);
    (op == "getShaderParameter" ? glGetShaderiv : glGetProgramiv)(n(0), p, v);
    return p == GL_COMPILE_STATUS || p == GL_LINK_STATUS ||
                   p == GL_VALIDATE_STATUS || p == GL_DELETE_STATUS
               ? boolean(v[0])
               : num(v[0]);
  }
  if (op == "getActiveAttrib" || op == "getActiveUniform") {
    char name[1024]{};
    GLint size = 0;
    GLenum type = 0;
    GLsizei len = 0;
    (op == "getActiveAttrib" ? glGetActiveAttrib : glGetActiveUniform)(
        n(0), n(1), sizeof name, &len, &size, &type, name);
    if (!len) return JSValueMakeNull(c);
    auto o = JSObjectMake(c, nullptr, nullptr);
    set(c, o, "name", str(c, name));
    set(c, o, "size", num(size));
    set(c, o, "type", num(type));
    return o;
  }
  if (op == "bindAttribLocation") {
    glBindAttribLocation(n(0), n(1), a.s(2).c_str());
    return undef;
  }
  if (op == "getUniformLocation" || op == "getAttribLocation")
    return num((op == "getUniformLocation"
                    ? glGetUniformLocation
                    : glGetAttribLocation)(n(0), a.s(1).c_str()));
  if (op == "bufferData" || op == "bufferSubData") {
    bool sub = op == "bufferSubData";
    int target = n(0), usage = n(sub ? 1 : 2);
    if (target != GL_ARRAY_BUFFER && target != GL_ELEMENT_ARRAY_BUFFER &&
        target != GL_UNIFORM_BUFFER)
      throw Error("Unsupported buffer target");
    if (!sub && JSValueIsNumber(c, a[1])) {
      int size = n(1);
      if (size < 0 || size > 268435456) throw Error("Invalid buffer size");
      glBufferData(target, size, nullptr, usage);
    } else {
      auto data = bytes(c, a[sub ? 2 : 1]);
      if (sub)
        glBufferSubData(target, usage, data.size(), data.data());
      else
        glBufferData(target, data.size(), data.data(), usage);
    }
    return undef;
  }
  if (op == "vertexAttribPointer" || op == "vertexAttribIPointer") {
    if (!integer(GL_ARRAY_BUFFER_BINDING))
      throw Error("Vertex buffer required");
    bool integral = op == "vertexAttribIPointer";
    int offset = n(integral ? 4 : 5);
    if (offset < 0) throw Error("Invalid vertex offset");
    auto ptr = reinterpret_cast<const void*>(uintptr_t(offset));
    if (integral)
      glVertexAttribIPointer(n(0), n(1), n(2), n(3), ptr);
    else
      glVertexAttribPointer(n(0), n(1), n(2), n(3), n(4), ptr);
    return undef;
  }
  if (op == "drawElements" || op == "drawElementsInstanced") {
    if (!integer(GL_ELEMENT_ARRAY_BUFFER_BINDING) || n(3) < 0)
      throw Error("Invalid element buffer or offset");
    auto ptr = reinterpret_cast<const void*>(uintptr_t(n(3)));
    if (op == "drawElements")
      glDrawElements(n(0), n(1), n(2), ptr);
    else
      glDrawElementsInstanced(n(0), n(1), n(2), ptr, n(4));
    drew = true;
    return undef;
  }
  if (op == "drawBuffers") {
    auto v = bytes(c, a[0]);
    if (v.size() % 4 || uintptr_t(v.data()) % 4)
      throw Error("Invalid draw buffers");
    glDrawBuffers(v.size() / 4, reinterpret_cast<const GLenum*>(v.data()));
    return undef;
  }
  if (op == "readPixels") {
    int x = n(0), y = n(1), w = n(2), h = n(3), f = n(4), t = n(5);
    auto data = bytes(c, a[6]);
    checkLayout(true, w, h, pixelSize(f, t), data.size());
    glReadPixels(x, y, w, h, f, t, const_cast<uint8_t*>(data.data()));
    return undef;
  }
  if (op == "texImage2D" || op == "texSubImage2D") {
    bool sub = op == "texSubImage2D";
    int target = n(0), level = n(1), x = n(2), y = n(3), w = n(sub ? 4 : 3),
        h = n(sub ? 5 : 4), f = n(6), t = n(7);
    bool empty = JSValueIsNull(c, a[8]);
    if (empty && sub) throw Error("Missing texture data");
    auto bpp = pixelSize(f, t);
    auto data = empty ? std::span<const uint8_t>{} : bytes(c, a[8]);
    checkLayout(false, w, h, bpp, empty ? SIZE_MAX : data.size());
    auto pixels = data.data();
    if (!empty && (flip || premul) && f == GL_RGBA && t == GL_UNSIGNED_BYTE) {
      if (integer(GL_UNPACK_ROW_LENGTH) || integer(GL_UNPACK_SKIP_ROWS) ||
          integer(GL_UNPACK_SKIP_PIXELS) || integer(GL_UNPACK_ALIGNMENT) > 4)
        throw Error("Unsupported converted row stride");
      scratch.resize(size_t(w) * h * 4);
      for (int j = 0; j < h; ++j) {
        auto dst = scratch.data() + size_t(j) * w * 4;
        memcpy(dst, pixels + size_t(flip ? h - j - 1 : j) * w * 4, w * 4);
        if (premul)
          for (int k = 0; k < w * 4; k += 4)
            for (int l = 0; l < 3; l++)
              dst[k + l] = (dst[k + l] * dst[k + 3] + 127) / 255;
      }
      pixels = scratch.data();
    }
    auto id = integer(GL_TEXTURE_BINDING_2D);
    if (sub) {
      textures[id].owner.reset();
      glTexSubImage2D(target, level, x, y, w, h, f, t, pixels);
    } else {
      if (target == GL_TEXTURE_2D && !level) textures[id] = {{}, 0, w, h};
      glTexImage2D(target, level, x, w, h, 0, f, t, pixels);
    }
    return undef;
  }
  if (op == "bindBuffer" &&
      (n(0) == GL_PIXEL_PACK_BUFFER || n(0) == GL_PIXEL_UNPACK_BUFFER))
    throw Error("PBO unsupported");
  if (op == "copyTexSubImage2D" || op == "texStorage2D")
    textures.erase(integer(GL_TEXTURE_BINDING_2D));
  if (op == "framebufferTexture2D") textures[n(3)].owner.reset();
  if (op == "clear" || op == "drawArrays" || op == "drawArraysInstanced" ||
      op == "blitFramebuffer")
    drew = true;
  if (op == "createBuffer") {
    GLuint id = 0;
    glGenBuffers(1, &id);
    if (id) Buffer.insert(id);
    return num(id);
  }
  if (op == "deleteBuffer") {
    GLuint id = n(0);
    if (Buffer.erase(id)) {
      glDeleteBuffers(1, &id);
    }
    return undef;
  }
  if (op == "createVertexArray") {
    GLuint id = 0;
    glGenVertexArrays(1, &id);
    if (id) VertexArray.insert(id);
    return num(id);
  }
  if (op == "deleteVertexArray") {
    GLuint id = n(0);
    if (VertexArray.erase(id)) {
      glDeleteVertexArrays(1, &id);
    }
    return undef;
  }
  if (op == "createTexture") {
    GLuint id = 0;
    glGenTextures(1, &id);
    if (id) TextureIds.insert(id);
    return num(id);
  }
  if (op == "deleteTexture") {
    GLuint id = n(0);
    if (TextureIds.erase(id)) {
      glDeleteTextures(1, &id);
      textures.erase(id);
    }
    return undef;
  }
  if (op == "createFramebuffer") {
    GLuint id = 0;
    glGenFramebuffers(1, &id);
    if (id) Framebuffer.insert(id);
    return num(id);
  }
  if (op == "deleteFramebuffer") {
    GLuint id = n(0);
    if (Framebuffer.erase(id)) {
      glDeleteFramebuffers(1, &id);
    }
    return undef;
  }
  if (op == "createRenderbuffer") {
    GLuint id = 0;
    glGenRenderbuffers(1, &id);
    if (id) Renderbuffer.insert(id);
    return num(id);
  }
  if (op == "deleteRenderbuffer") {
    GLuint id = n(0);
    if (Renderbuffer.erase(id)) {
      glDeleteRenderbuffers(1, &id);
    }
    return undef;
  }
  if (op == "createProgram") {
    GLuint id = 0;
    id = glCreateProgram();
    if (id) Program.insert(id);
    return num(id);
  }
  if (op == "deleteProgram") {
    GLuint id = n(0);
    if (Program.erase(id)) {
      glDeleteProgram(id);
    }
    return undef;
  }
  if (op == "createShader") {
    GLuint id = 0;
    id = glCreateShader(n(0));
    if (id) Shader.insert(id);
    return num(id);
  }
  if (op == "deleteShader") {
    GLuint id = n(0);
    if (Shader.erase(id)) {
      glDeleteShader(id);
    }
    return undef;
  }
  if (op.starts_with("uniform") && op.ends_with("v")) {
    bool matrix = op.starts_with("uniformMatrix");
    int loc = n(0);
    if (matrix && n(1)) throw Error("Transpose unsupported");
    auto data = bytes(c, a[matrix ? 2 : 1]);
    if (data.size() % 4 || uintptr_t(data.data()) % 4)
      throw Error("Misaligned uniform");
    const auto* f = reinterpret_cast<const GLfloat*>(data.data());
    const auto* i = reinterpret_cast<const GLint*>(data.data());
    auto count = [&](int width) {
      if (data.size() % (4 * width)) throw Error("Invalid uniform length");
      return GLsizei(data.size() / (4 * width));
    };
    if (op == "uniform1fv") {
      glUniform1fv(loc, count(1), f);
      return undef;
    }
    if (op == "uniform2fv") {
      glUniform2fv(loc, count(2), f);
      return undef;
    }
    if (op == "uniform3fv") {
      glUniform3fv(loc, count(3), f);
      return undef;
    }
    if (op == "uniform4fv") {
      glUniform4fv(loc, count(4), f);
      return undef;
    }
    if (op == "uniform1iv") {
      glUniform1iv(loc, count(1), i);
      return undef;
    }
    if (op == "uniform2iv") {
      glUniform2iv(loc, count(2), i);
      return undef;
    }
    if (op == "uniform3iv") {
      glUniform3iv(loc, count(3), i);
      return undef;
    }
    if (op == "uniform4iv") {
      glUniform4iv(loc, count(4), i);
      return undef;
    }
    if (op == "uniformMatrix2fv") {
      glUniformMatrix2fv(loc, count(4), GL_FALSE, f);
      return undef;
    }
    if (op == "uniformMatrix3fv") {
      glUniformMatrix3fv(loc, count(9), GL_FALSE, f);
      return undef;
    }
    if (op == "uniformMatrix4fv") {
      glUniformMatrix4fv(loc, count(16), GL_FALSE, f);
      return undef;
    }
  }
  if (op == "viewport") return invoke(a, glViewport);
  if (op == "scissor") return invoke(a, glScissor);
  if (op == "clearColor") return invoke(a, glClearColor);
  if (op == "clearDepth") return invoke(a, glClearDepthf);
  if (op == "clearStencil") return invoke(a, glClearStencil);
  if (op == "clear") return invoke(a, glClear);
  if (op == "enable") return invoke(a, glEnable);
  if (op == "disable") return invoke(a, glDisable);
  if (op == "isEnabled") return invoke(a, glIsEnabled);
  if (op == "blendFunc") return invoke(a, glBlendFunc);
  if (op == "blendFuncSeparate") return invoke(a, glBlendFuncSeparate);
  if (op == "blendEquation") return invoke(a, glBlendEquation);
  if (op == "blendEquationSeparate") return invoke(a, glBlendEquationSeparate);
  if (op == "blendColor") return invoke(a, glBlendColor);
  if (op == "colorMask") return invoke(a, glColorMask);
  if (op == "depthMask") return invoke(a, glDepthMask);
  if (op == "depthFunc") return invoke(a, glDepthFunc);
  if (op == "depthRange") return invoke(a, glDepthRangef);
  if (op == "cullFace") return invoke(a, glCullFace);
  if (op == "frontFace") return invoke(a, glFrontFace);
  if (op == "lineWidth") return invoke(a, glLineWidth);
  if (op == "polygonOffset") return invoke(a, glPolygonOffset);
  if (op == "stencilFunc") return invoke(a, glStencilFunc);
  if (op == "stencilFuncSeparate") return invoke(a, glStencilFuncSeparate);
  if (op == "stencilMask") return invoke(a, glStencilMask);
  if (op == "stencilMaskSeparate") return invoke(a, glStencilMaskSeparate);
  if (op == "stencilOp") return invoke(a, glStencilOp);
  if (op == "stencilOpSeparate") return invoke(a, glStencilOpSeparate);
  if (op == "hint") return invoke(a, glHint);
  if (op == "flush") return invoke(a, glFlush);
  if (op == "finish") return invoke(a, glFinish);
  if (op == "isBuffer") return invoke(a, glIsBuffer);
  if (op == "isTexture") return invoke(a, glIsTexture);
  if (op == "isFramebuffer") return invoke(a, glIsFramebuffer);
  if (op == "isRenderbuffer") return invoke(a, glIsRenderbuffer);
  if (op == "isProgram") return invoke(a, glIsProgram);
  if (op == "isShader") return invoke(a, glIsShader);
  if (op == "sampleCoverage") return invoke(a, glSampleCoverage);
  if (op == "bindBuffer") return invoke(a, glBindBuffer);
  if (op == "bindVertexArray") return invoke(a, glBindVertexArray);
  if (op == "isVertexArray") return invoke(a, glIsVertexArray);
  if (op == "enableVertexAttribArray")
    return invoke(a, glEnableVertexAttribArray);
  if (op == "disableVertexAttribArray")
    return invoke(a, glDisableVertexAttribArray);
  if (op == "vertexAttribDivisor") return invoke(a, glVertexAttribDivisor);
  if (op == "vertexAttrib1f") return invoke(a, glVertexAttrib1f);
  if (op == "vertexAttrib2f") return invoke(a, glVertexAttrib2f);
  if (op == "vertexAttrib3f") return invoke(a, glVertexAttrib3f);
  if (op == "vertexAttrib4f") return invoke(a, glVertexAttrib4f);
  if (op == "compileShader") return invoke(a, glCompileShader);
  if (op == "attachShader") return invoke(a, glAttachShader);
  if (op == "detachShader") return invoke(a, glDetachShader);
  if (op == "linkProgram") return invoke(a, glLinkProgram);
  if (op == "validateProgram") return invoke(a, glValidateProgram);
  if (op == "useProgram") return invoke(a, glUseProgram);
  if (op == "uniform1i") return invoke(a, glUniform1i);
  if (op == "uniform2i") return invoke(a, glUniform2i);
  if (op == "uniform3i") return invoke(a, glUniform3i);
  if (op == "uniform4i") return invoke(a, glUniform4i);
  if (op == "uniform1f") return invoke(a, glUniform1f);
  if (op == "uniform2f") return invoke(a, glUniform2f);
  if (op == "uniform3f") return invoke(a, glUniform3f);
  if (op == "uniform4f") return invoke(a, glUniform4f);
  if (op == "activeTexture") return invoke(a, glActiveTexture);
  if (op == "bindTexture") return invoke(a, glBindTexture);
  if (op == "texParameteri") return invoke(a, glTexParameteri);
  if (op == "texParameterf") return invoke(a, glTexParameterf);
  if (op == "generateMipmap") return invoke(a, glGenerateMipmap);
  if (op == "texStorage2D") return invoke(a, glTexStorage2D);
  if (op == "copyTexSubImage2D") return invoke(a, glCopyTexSubImage2D);
  if (op == "bindFramebuffer") return invoke(a, glBindFramebuffer);
  if (op == "framebufferTexture2D") return invoke(a, glFramebufferTexture2D);
  if (op == "framebufferRenderbuffer")
    return invoke(a, glFramebufferRenderbuffer);
  if (op == "checkFramebufferStatus")
    return invoke(a, glCheckFramebufferStatus);
  if (op == "bindRenderbuffer") return invoke(a, glBindRenderbuffer);
  if (op == "renderbufferStorage") return invoke(a, glRenderbufferStorage);
  if (op == "renderbufferStorageMultisample")
    return invoke(a, glRenderbufferStorageMultisample);
  if (op == "blitFramebuffer") return invoke(a, glBlitFramebuffer);
  if (op == "drawArrays") return invoke(a, glDrawArrays);
  if (op == "drawArraysInstanced") return invoke(a, glDrawArraysInstanced);
  throw Error("Unsupported GL operation");
}
Value WebGL::image(const Args& a, bool fast, const DecodedImage& d,
                   std::weak_ptr<int> owner, uint64_t revision, bool canvas,
                   SkIRect dirty, uint64_t baseRevision) {
  if (!active) throw Error("No GLES context");
  bool sub = JSValueToBoolean(a.c, a[fast ? 1 : 0]);
  auto num = [&](int v) { return JSValueMakeNumber(a.c, v); };
  auto id = integer(GL_TEXTURE_BINDING_2D);
  if (!id || integer(GL_UNPACK_ROW_LENGTH) || integer(GL_UNPACK_SKIP_ROWS) ||
      integer(GL_UNPACK_SKIP_PIXELS) ||
      integer(GL_PIXEL_UNPACK_BUFFER_BINDING)) {
    if (fast) return num(0);
    throw Error("Invalid unpack state");
  }
  int x = 0, y = 0, level = 0;
  if (!fast) {
    if (a.n(2) != GL_TEXTURE_2D || a.n(sub ? 6 : 5) != GL_RGBA ||
        a.n(sub ? 7 : 6) != GL_UNSIGNED_BYTE || (!sub && a.n(4) != GL_RGBA))
      throw Error("Unsupported native image format");
    level = a.n(3);
    if (sub) {
      x = a.n(4);
      y = a.n(5);
    }
  }
  auto& last = textures[id];
  int w = d.width, h = d.height;
  bool match = last.w == w && last.h == h &&
               last.owner.lock() == owner.lock() && last.flip == flip &&
               last.premul == premul;
  if (fast && sub && match && last.revision == revision) return num(3);
  if (sub && fast && (!last.w || w > last.w || h > last.h)) return num(0);
  auto* src = static_cast<const uint8_t*>(d.pool_pixels);
  if (!src || !w || !h || d.byte_size < size_t(d.stride_bytes) * h)
    throw Error("Bad image view");
  bool partial = fast && sub && match && last.revision == baseRevision && canvas && !dirty.isEmpty() && !flip;
  if (partial) {
    x = dirty.x();
    y = dirty.y();
    w = dirty.width();
    h = dirty.height();
    src += size_t(y) * d.stride_bytes + x * 4;
  }
  if (flip || canvas != premul) {
    scratch.resize(size_t(w) * h * 4);
    for (int j = 0; j < h; ++j) {
      auto p = src + size_t(flip ? h - j - 1 : j) * d.stride_bytes;
      auto q = scratch.data() + size_t(j) * w * 4;
      memcpy(q, p, w * 4);
      if (canvas != premul)
        for (int k = 0; k < w * 4; k += 4) {
          int alpha = p[k + 3];
          for (int l = 0; l < 3; l++) {
            int v = p[k + l];
            q[k + l] = premul  ? (v * alpha + 127) / 255
                       : alpha ? std::min(255, (v * 255 + alpha / 2) / alpha)
                               : 0;
          }
        }
    }
    src = scratch.data();
  } else if (partial)
    glPixelStorei(GL_UNPACK_ROW_LENGTH, d.width);
  int alignment = integer(GL_UNPACK_ALIGNMENT);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  if (sub)
    glTexSubImage2D(GL_TEXTURE_2D, level, x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE,
                    src);
  else
    glTexImage2D(GL_TEXTURE_2D, level, GL_RGBA, w, h, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, src);
  glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
  if (partial) glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  GLenum rc = glGetError();
  if (rc) {
    if (!error) error = rc;
    last.owner.reset();
    return num(0);
  }
  if (!level &&
      (!sub || (fast && last.w == int(d.width) && last.h == int(d.height))))
    last = {owner, revision, int(d.width), int(d.height), flip, premul};
  else
    last.owner.reset();
  return num(canvas ? 1 : 2);
}
}  // namespace nxrpg::jsc_mvz
