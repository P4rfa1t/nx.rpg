#include "v8_runtime_internal.hpp"

#if defined(NXRPG_HAS_SWITCH_V8)
#include <GLES3/gl3.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace nxrpg::jsc_mvz {

namespace {

constexpr GLenum kUnpackFlipYWebGL = 0x9240;
constexpr GLenum kUnpackPremultiplyAlphaWebGL = 0x9241;
constexpr GLenum kUnpackColorspaceConversionWebGL = 0x9243;

inline GLint arg_i32(v8::Local<v8::Context> ctx, const v8::FunctionCallbackInfo<v8::Value>& info, int idx, GLint def = 0) {
  if (idx >= info.Length() || info[idx]->IsUndefined() || info[idx]->IsNull()) return def;
  return info[idx]->Int32Value(ctx).FromMaybe(def);
}

inline GLuint arg_u32(v8::Local<v8::Context> ctx, const v8::FunctionCallbackInfo<v8::Value>& info, int idx, GLuint def = 0) {
  if (idx >= info.Length() || info[idx]->IsUndefined() || info[idx]->IsNull()) return def;
  return info[idx]->Uint32Value(ctx).FromMaybe(def);
}

inline GLfloat arg_f32(v8::Local<v8::Context> ctx, const v8::FunctionCallbackInfo<v8::Value>& info, int idx, GLfloat def = 0.0f) {
  if (idx >= info.Length() || info[idx]->IsUndefined() || info[idx]->IsNull()) return def;
  return static_cast<GLfloat>(info[idx]->NumberValue(ctx).FromMaybe(def));
}

inline GLboolean arg_bool(v8::Isolate* iso, const v8::FunctionCallbackInfo<v8::Value>& info, int idx, bool def = false) {
  if (idx >= info.Length() || info[idx]->IsUndefined() || info[idx]->IsNull()) return def ? GL_TRUE : GL_FALSE;
  return info[idx]->BooleanValue(iso) ? GL_TRUE : GL_FALSE;
}

v8::Local<v8::Value> wrap_gl_handle(v8::Isolate* iso, v8::Local<v8::Context> ctx, GLuint id) {
  if (id == 0) return v8::Null(iso);
  auto* rt = runtime_from_isolate(iso);
  auto key = (rt && !rt->k_gl_id.IsEmpty()) ? rt->k_gl_id.Get(iso) : to_v8_str(iso, "__glId");
  auto obj = v8::Object::New(iso);
  (void)obj->Set(ctx, key, v8::Integer::NewFromUnsigned(iso, id));
  return obj;
}

GLuint unwrap_gl_handle(v8::Isolate* iso, v8::Local<v8::Context> ctx, v8::Local<v8::Value> val) {
  if (val.IsEmpty() || val->IsNull() || val->IsUndefined()) return 0;
  if (val->IsNumber()) return val->Uint32Value(ctx).FromMaybe(0);
  if (val->IsObject()) {
    auto* rt = runtime_from_isolate(iso);
    auto key = (rt && !rt->k_gl_id.IsEmpty()) ? rt->k_gl_id.Get(iso) : to_v8_str(iso, "__glId");
    v8::Local<v8::Value> id_val;
    if (val.As<v8::Object>()->Get(ctx, key).ToLocal(&id_val) && id_val->IsNumber()) {
      return id_val->Uint32Value(ctx).FromMaybe(0);
    }
  }
  return 0;
}

v8::Local<v8::Value> wrap_uniform_loc(v8::Isolate* iso, v8::Local<v8::Context> ctx, GLint loc) {
  if (loc < 0) return v8::Null(iso);
  auto* rt = runtime_from_isolate(iso);
  auto key = (rt && !rt->k_gl_loc.IsEmpty()) ? rt->k_gl_loc.Get(iso) : to_v8_str(iso, "__glLoc");
  auto obj = v8::Object::New(iso);
  (void)obj->Set(ctx, key, v8::Integer::New(iso, loc));
  return obj;
}

GLint unwrap_uniform_loc(v8::Isolate* iso, v8::Local<v8::Context> ctx, v8::Local<v8::Value> val) {
  if (val.IsEmpty() || val->IsNull() || val->IsUndefined()) return -1;
  if (val->IsNumber()) return val->Int32Value(ctx).FromMaybe(-1);
  if (val->IsObject()) {
    auto* rt = runtime_from_isolate(iso);
    auto key = (rt && !rt->k_gl_loc.IsEmpty()) ? rt->k_gl_loc.Get(iso) : to_v8_str(iso, "__glLoc");
    v8::Local<v8::Value> loc_val;
    if (val.As<v8::Object>()->Get(ctx, key).ToLocal(&loc_val) && loc_val->IsNumber()) {
      return loc_val->Int32Value(ctx).FromMaybe(-1);
    }
  }
  return -1;
}

inline GLuint current_bound_tex2d(WebGameRuntime::Impl* rt) {
  if (!rt) return 0;
  return rt->gl_bound_tex2d_units[rt->gl_active_tex_unit & 31u];
}

bool read_float_array(v8::Isolate* iso, v8::Local<v8::Context> ctx, v8::Local<v8::Value> val, std::vector<GLfloat>& out) {
  out.clear();
  if (val.IsEmpty() || val->IsNull() || val->IsUndefined()) return false;
  if (val->IsFloat32Array()) {
    auto arr = val.As<v8::Float32Array>();
    const std::size_t n = arr->Length();
    out.resize(n);
    auto store = arr->Buffer()->GetBackingStore();
    if (store && n > 0) {
      std::memcpy(out.data(), static_cast<const std::uint8_t*>(store->Data()) + arr->ByteOffset(), n * sizeof(GLfloat));
    }
    return true;
  }
  if (val->IsArray()) {
    auto arr = val.As<v8::Array>();
    const std::uint32_t n = arr->Length();
    out.resize(n);
    for (std::uint32_t i = 0; i < n; ++i) {
      v8::Local<v8::Value> elem;
      out[i] = arr->Get(ctx, i).ToLocal(&elem) ? static_cast<GLfloat>(elem->NumberValue(ctx).FromMaybe(0.0)) : 0.0f;
    }
    return true;
  }
  if (val->IsArrayBufferView()) {
    auto view = val.As<v8::ArrayBufferView>();
    const std::size_t n = view->ByteLength() / sizeof(GLfloat);
    out.resize(n);
    auto store = view->Buffer()->GetBackingStore();
    if (store && n > 0) {
      std::memcpy(out.data(), static_cast<const std::uint8_t*>(store->Data()) + view->ByteOffset(), n * sizeof(GLfloat));
    }
    return true;
  }
  (void)iso;
  return false;
}

bool read_int_array(v8::Isolate* iso, v8::Local<v8::Context> ctx, v8::Local<v8::Value> val, std::vector<GLint>& out) {
  out.clear();
  if (val.IsEmpty() || val->IsNull() || val->IsUndefined()) return false;
  if (val->IsInt32Array()) {
    auto arr = val.As<v8::Int32Array>();
    const std::size_t n = arr->Length();
    out.resize(n);
    auto store = arr->Buffer()->GetBackingStore();
    if (store && n > 0) {
      std::memcpy(out.data(), static_cast<const std::uint8_t*>(store->Data()) + arr->ByteOffset(), n * sizeof(GLint));
    }
    return true;
  }
  if (val->IsArray()) {
    auto arr = val.As<v8::Array>();
    const std::uint32_t n = arr->Length();
    out.resize(n);
    for (std::uint32_t i = 0; i < n; ++i) {
      v8::Local<v8::Value> elem;
      out[i] = arr->Get(ctx, i).ToLocal(&elem) ? elem->Int32Value(ctx).FromMaybe(0) : 0;
    }
    return true;
  }
  (void)iso;
  return false;
}

const std::uint8_t* prepare_rgba8_upload(
    WebGameRuntime::Impl* rt,
    const std::uint8_t* src,
    std::uint32_t w,
    std::uint32_t h,
    std::uint32_t stride,
    bool src_premultiplied = false) {
  if (!src || w == 0 || h == 0) return nullptr;
  const std::size_t row_bytes = static_cast<std::size_t>(w) * 4u;
  if (stride == 0) stride = static_cast<std::uint32_t>(row_bytes);
  const bool need_premul = (!src_premultiplied && rt->gl_unpack_premultiply);
  const bool need_unpremul = (src_premultiplied && !rt->gl_unpack_premultiply);
  if (!rt->gl_unpack_flip_y && !need_premul && !need_unpremul && stride == row_bytes) {
    return src;
  }
  rt->gl_unpack_scratch.resize(row_bytes * h);
  for (std::uint32_t y = 0; y < h; ++y) {
    const std::uint32_t src_y = rt->gl_unpack_flip_y ? (h - 1u - y) : y;
    const std::uint8_t* srow = src + static_cast<std::size_t>(src_y) * stride;
    std::uint8_t* drow = rt->gl_unpack_scratch.data() + static_cast<std::size_t>(y) * row_bytes;
    if (!need_premul && !need_unpremul) {
      std::memcpy(drow, srow, row_bytes);
    } else if (need_premul) {
      for (std::uint32_t x = 0; x < w; ++x) {
        const std::uint32_t a = srow[x * 4 + 3];
        drow[x * 4 + 0] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(srow[x * 4 + 0]) * a + 127u) / 255u);
        drow[x * 4 + 1] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(srow[x * 4 + 1]) * a + 127u) / 255u);
        drow[x * 4 + 2] = static_cast<std::uint8_t>((static_cast<std::uint32_t>(srow[x * 4 + 2]) * a + 127u) / 255u);
        drow[x * 4 + 3] = static_cast<std::uint8_t>(a);
      }
    } else {
      for (std::uint32_t x = 0; x < w; ++x) {
        const std::uint32_t a = srow[x * 4 + 3];
        if (a == 0) {
          drow[x * 4 + 0] = drow[x * 4 + 1] = drow[x * 4 + 2] = drow[x * 4 + 3] = 0;
        } else if (a == 255) {
          drow[x * 4 + 0] = srow[x * 4 + 0];
          drow[x * 4 + 1] = srow[x * 4 + 1];
          drow[x * 4 + 2] = srow[x * 4 + 2];
          drow[x * 4 + 3] = 255;
        } else {
          drow[x * 4 + 0] = static_cast<std::uint8_t>(std::min(255u, (static_cast<std::uint32_t>(srow[x * 4 + 0]) * 255u + a / 2u) / a));
          drow[x * 4 + 1] = static_cast<std::uint8_t>(std::min(255u, (static_cast<std::uint32_t>(srow[x * 4 + 1]) * 255u + a / 2u) / a));
          drow[x * 4 + 2] = static_cast<std::uint8_t>(std::min(255u, (static_cast<std::uint32_t>(srow[x * 4 + 2]) * 255u + a / 2u) / a));
          drow[x * 4 + 3] = static_cast<std::uint8_t>(a);
        }
      }
    }
  }
  return rt->gl_unpack_scratch.data();
}

// --- GL state, viewport, clear, blend, depth, stencil ---

void gl_viewport(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glViewport(arg_i32(ctx, info, 0), arg_i32(ctx, info, 1), arg_i32(ctx, info, 2), arg_i32(ctx, info, 3));
}
void gl_scissor(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glScissor(arg_i32(ctx, info, 0), arg_i32(ctx, info, 1), arg_i32(ctx, info, 2), arg_i32(ctx, info, 3));
}
void gl_clear_color(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glClearColor(arg_f32(ctx, info, 0), arg_f32(ctx, info, 1), arg_f32(ctx, info, 2), arg_f32(ctx, info, 3));
}
void gl_clear_depth(const v8::FunctionCallbackInfo<v8::Value>& info) {
  glClearDepthf(arg_f32(info.GetIsolate()->GetCurrentContext(), info, 0, 1.0f));
}
void gl_clear_stencil(const v8::FunctionCallbackInfo<v8::Value>& info) {
  glClearStencil(arg_i32(info.GetIsolate()->GetCurrentContext(), info, 0));
}
void gl_clear(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto* rt = runtime_from_isolate(iso);
  glClear(arg_u32(iso->GetCurrentContext(), info, 0));
  if (rt && rt->gl_bound_fbo == 0) rt->drew_this_frame = true;
}
void gl_enable(const v8::FunctionCallbackInfo<v8::Value>& info) {
  glEnable(arg_u32(info.GetIsolate()->GetCurrentContext(), info, 0));
}
void gl_disable(const v8::FunctionCallbackInfo<v8::Value>& info) {
  glDisable(arg_u32(info.GetIsolate()->GetCurrentContext(), info, 0));
}
void gl_is_enabled(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  info.GetReturnValue().Set(v8::Boolean::New(iso, glIsEnabled(arg_u32(iso->GetCurrentContext(), info, 0)) == GL_TRUE));
}
void gl_blend_func(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glBlendFunc(arg_u32(ctx, info, 0), arg_u32(ctx, info, 1));
}
void gl_blend_func_separate(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glBlendFuncSeparate(arg_u32(ctx, info, 0), arg_u32(ctx, info, 1), arg_u32(ctx, info, 2), arg_u32(ctx, info, 3));
}
void gl_blend_equation(const v8::FunctionCallbackInfo<v8::Value>& info) {
  glBlendEquation(arg_u32(info.GetIsolate()->GetCurrentContext(), info, 0));
}
void gl_blend_equation_separate(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glBlendEquationSeparate(arg_u32(ctx, info, 0), arg_u32(ctx, info, 1));
}
void gl_blend_color(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glBlendColor(arg_f32(ctx, info, 0), arg_f32(ctx, info, 1), arg_f32(ctx, info, 2), arg_f32(ctx, info, 3));
}
void gl_color_mask(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  glColorMask(arg_bool(iso, info, 0), arg_bool(iso, info, 1), arg_bool(iso, info, 2), arg_bool(iso, info, 3));
}
void gl_depth_mask(const v8::FunctionCallbackInfo<v8::Value>& info) {
  glDepthMask(arg_bool(info.GetIsolate(), info, 0));
}
void gl_depth_func(const v8::FunctionCallbackInfo<v8::Value>& info) {
  glDepthFunc(arg_u32(info.GetIsolate()->GetCurrentContext(), info, 0));
}
void gl_depth_range(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glDepthRangef(arg_f32(ctx, info, 0), arg_f32(ctx, info, 1));
}
void gl_cull_face(const v8::FunctionCallbackInfo<v8::Value>& info) {
  glCullFace(arg_u32(info.GetIsolate()->GetCurrentContext(), info, 0));
}
void gl_front_face(const v8::FunctionCallbackInfo<v8::Value>& info) {
  glFrontFace(arg_u32(info.GetIsolate()->GetCurrentContext(), info, 0));
}
void gl_line_width(const v8::FunctionCallbackInfo<v8::Value>& info) {
  glLineWidth(arg_f32(info.GetIsolate()->GetCurrentContext(), info, 0, 1.0f));
}
void gl_polygon_offset(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glPolygonOffset(arg_f32(ctx, info, 0), arg_f32(ctx, info, 1));
}
void gl_stencil_func(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glStencilFunc(arg_u32(ctx, info, 0), arg_i32(ctx, info, 1), arg_u32(ctx, info, 2));
}
void gl_stencil_func_separate(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glStencilFuncSeparate(arg_u32(ctx, info, 0), arg_u32(ctx, info, 1), arg_i32(ctx, info, 2), arg_u32(ctx, info, 3));
}
void gl_stencil_mask(const v8::FunctionCallbackInfo<v8::Value>& info) {
  glStencilMask(arg_u32(info.GetIsolate()->GetCurrentContext(), info, 0));
}
void gl_stencil_mask_separate(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glStencilMaskSeparate(arg_u32(ctx, info, 0), arg_u32(ctx, info, 1));
}
void gl_stencil_op(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glStencilOp(arg_u32(ctx, info, 0), arg_u32(ctx, info, 1), arg_u32(ctx, info, 2));
}
void gl_stencil_op_separate(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glStencilOpSeparate(arg_u32(ctx, info, 0), arg_u32(ctx, info, 1), arg_u32(ctx, info, 2), arg_u32(ctx, info, 3));
}
void gl_pixel_storei(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);
  const GLenum pname = arg_u32(ctx, info, 0);
  const GLint param = (info.Length() >= 2 && info[1]->IsBoolean())
                          ? (info[1]->BooleanValue(iso) ? 1 : 0)
                          : arg_i32(ctx, info, 1);
  if (pname == kUnpackFlipYWebGL) {
    if (rt) rt->gl_unpack_flip_y = (param != 0);
    return;
  }
  if (pname == kUnpackPremultiplyAlphaWebGL) {
    if (rt) rt->gl_unpack_premultiply = (param != 0);
    return;
  }
  if (pname == kUnpackColorspaceConversionWebGL) {
    return;
  }
  glPixelStorei(pname, param);
}
void gl_hint(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glHint(arg_u32(ctx, info, 0), arg_u32(ctx, info, 1));
}
void gl_flush(const v8::FunctionCallbackInfo<v8::Value>&) { glFlush(); }
void gl_finish(const v8::FunctionCallbackInfo<v8::Value>&) { glFinish(); }
void gl_get_error(const v8::FunctionCallbackInfo<v8::Value>& info) {
  info.GetReturnValue().Set(v8::Integer::NewFromUnsigned(info.GetIsolate(), glGetError()));
}
void gl_is_context_lost(const v8::FunctionCallbackInfo<v8::Value>& info) {
  info.GetReturnValue().Set(v8::Boolean::New(info.GetIsolate(), false));
}
void gl_is_buffer(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  const GLuint id = unwrap_gl_handle(iso, iso->GetCurrentContext(), info.Length() >= 1 ? info[0] : v8::Local<v8::Value>());
  info.GetReturnValue().Set(v8::Boolean::New(iso, id != 0 && glIsBuffer(id) == GL_TRUE));
}
void gl_is_texture(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  const GLuint id = unwrap_gl_handle(iso, iso->GetCurrentContext(), info.Length() >= 1 ? info[0] : v8::Local<v8::Value>());
  info.GetReturnValue().Set(v8::Boolean::New(iso, id != 0 && glIsTexture(id) == GL_TRUE));
}
void gl_is_framebuffer(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  const GLuint id = unwrap_gl_handle(iso, iso->GetCurrentContext(), info.Length() >= 1 ? info[0] : v8::Local<v8::Value>());
  info.GetReturnValue().Set(v8::Boolean::New(iso, id != 0 && glIsFramebuffer(id) == GL_TRUE));
}
void gl_is_renderbuffer(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  const GLuint id = unwrap_gl_handle(iso, iso->GetCurrentContext(), info.Length() >= 1 ? info[0] : v8::Local<v8::Value>());
  info.GetReturnValue().Set(v8::Boolean::New(iso, id != 0 && glIsRenderbuffer(id) == GL_TRUE));
}
void gl_is_program(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  const GLuint id = unwrap_gl_handle(iso, iso->GetCurrentContext(), info.Length() >= 1 ? info[0] : v8::Local<v8::Value>());
  info.GetReturnValue().Set(v8::Boolean::New(iso, id != 0 && glIsProgram(id) == GL_TRUE));
}
void gl_is_shader(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  const GLuint id = unwrap_gl_handle(iso, iso->GetCurrentContext(), info.Length() >= 1 ? info[0] : v8::Local<v8::Value>());
  info.GetReturnValue().Set(v8::Boolean::New(iso, id != 0 && glIsShader(id) == GL_TRUE));
}
void gl_get_tex_parameter(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  GLint v = 0;
  glGetTexParameteriv(arg_u32(ctx, info, 0), arg_u32(ctx, info, 1), &v);
  info.GetReturnValue().Set(v8::Integer::New(iso, v));
}
void gl_get_buffer_parameter(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  GLint v = 0;
  glGetBufferParameteriv(arg_u32(ctx, info, 0), arg_u32(ctx, info, 1), &v);
  info.GetReturnValue().Set(v8::Integer::New(iso, v));
}
void gl_sample_coverage(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  glSampleCoverage(arg_f32(iso->GetCurrentContext(), info, 0, 1.0f), arg_bool(iso, info, 1));
}
void gl_vertex_attrib_1f(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glVertexAttrib1f(arg_u32(ctx, info, 0), arg_f32(ctx, info, 1));
}
void gl_vertex_attrib_2f(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glVertexAttrib2f(arg_u32(ctx, info, 0), arg_f32(ctx, info, 1), arg_f32(ctx, info, 2));
}
void gl_vertex_attrib_3f(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glVertexAttrib3f(arg_u32(ctx, info, 0), arg_f32(ctx, info, 1), arg_f32(ctx, info, 2), arg_f32(ctx, info, 3));
}

void gl_get_context_attributes(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto obj = v8::Object::New(iso);
  auto set_b = [&](std::string_view k, bool v) {
    (void)obj->Set(ctx, to_v8_str(iso, k), v8::Boolean::New(iso, v));
  };
  set_b("alpha", true);
  set_b("antialias", false);
  set_b("depth", true);
  set_b("failIfMajorPerformanceCaveat", false);
  set_b("premultipliedAlpha", true);
  set_b("preserveDrawingBuffer", false);
  set_b("stencil", true);
  set_b("desynchronized", false);
  info.GetReturnValue().Set(obj);
}

void gl_get_shader_precision_format(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  GLint range[2] = {127, 127};
  GLint precision = 23;
  glGetShaderPrecisionFormat(arg_u32(ctx, info, 0), arg_u32(ctx, info, 1), range, &precision);
  if (range[0] == 0 && range[1] == 0 && precision == 0) {
    range[0] = 127;
    range[1] = 127;
    precision = 23;
  }
  auto obj = v8::Object::New(iso);
  (void)obj->Set(ctx, to_v8_str(iso, "rangeMin"), v8::Integer::New(iso, range[0]));
  (void)obj->Set(ctx, to_v8_str(iso, "rangeMax"), v8::Integer::New(iso, range[1]));
  (void)obj->Set(ctx, to_v8_str(iso, "precision"), v8::Integer::New(iso, precision));
  info.GetReturnValue().Set(obj);
}

void gl_get_parameter(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);
  const GLenum pname = arg_u32(ctx, info, 0);

  switch (pname) {
    case GL_VERSION:
      info.GetReturnValue().Set(to_v8_str(iso, "WebGL 2.0 (OpenGL ES 3.0 Mesa Switch)"));
      return;
    case GL_SHADING_LANGUAGE_VERSION:
      info.GetReturnValue().Set(to_v8_str(iso, "WebGL GLSL ES 3.00"));
      return;
    case GL_VENDOR:
    case GL_RENDERER: {
      const auto* s = reinterpret_cast<const char*>(glGetString(pname));
      info.GetReturnValue().Set(to_v8_str(iso, s ? s : "Mesa Switch"));
      return;
    }
    case kUnpackFlipYWebGL:
      info.GetReturnValue().Set(v8::Boolean::New(iso, rt && rt->gl_unpack_flip_y));
      return;
    case kUnpackPremultiplyAlphaWebGL:
      info.GetReturnValue().Set(v8::Boolean::New(iso, rt && rt->gl_unpack_premultiply));
      return;
    case GL_BLEND:
    case GL_CULL_FACE:
    case GL_DEPTH_TEST:
    case GL_DITHER:
    case GL_POLYGON_OFFSET_FILL:
    case GL_SAMPLE_ALPHA_TO_COVERAGE:
    case GL_SAMPLE_COVERAGE:
    case GL_SCISSOR_TEST:
    case GL_STENCIL_TEST:
    case GL_DEPTH_WRITEMASK: {
      GLboolean b = GL_FALSE;
      glGetBooleanv(pname, &b);
      info.GetReturnValue().Set(v8::Boolean::New(iso, b != GL_FALSE));
      return;
    }
    case GL_COLOR_WRITEMASK: {
      GLboolean b[4] = {};
      glGetBooleanv(pname, b);
      auto arr = v8::Array::New(iso, 4);
      for (int i = 0; i < 4; ++i) (void)arr->Set(ctx, i, v8::Boolean::New(iso, b[i] != GL_FALSE));
      info.GetReturnValue().Set(arr);
      return;
    }
    case GL_MAX_VIEWPORT_DIMS: {
      GLint v[2] = {};
      glGetIntegerv(pname, v);
      auto ab = v8::ArrayBuffer::New(iso, sizeof(v));
      std::memcpy(ab->GetBackingStore()->Data(), v, sizeof(v));
      info.GetReturnValue().Set(v8::Int32Array::New(ab, 0, 2));
      return;
    }
    case GL_VIEWPORT:
    case GL_SCISSOR_BOX: {
      GLint v[4] = {};
      glGetIntegerv(pname, v);
      auto ab = v8::ArrayBuffer::New(iso, sizeof(v));
      std::memcpy(ab->GetBackingStore()->Data(), v, sizeof(v));
      info.GetReturnValue().Set(v8::Int32Array::New(ab, 0, 4));
      return;
    }
    case GL_ALIASED_LINE_WIDTH_RANGE:
    case GL_ALIASED_POINT_SIZE_RANGE:
    case GL_DEPTH_RANGE: {
      GLfloat v[2] = {};
      glGetFloatv(pname, v);
      auto ab = v8::ArrayBuffer::New(iso, sizeof(v));
      std::memcpy(ab->GetBackingStore()->Data(), v, sizeof(v));
      info.GetReturnValue().Set(v8::Float32Array::New(ab, 0, 2));
      return;
    }
    case GL_COLOR_CLEAR_VALUE:
    case GL_BLEND_COLOR: {
      GLfloat v[4] = {};
      glGetFloatv(pname, v);
      auto ab = v8::ArrayBuffer::New(iso, sizeof(v));
      std::memcpy(ab->GetBackingStore()->Data(), v, sizeof(v));
      info.GetReturnValue().Set(v8::Float32Array::New(ab, 0, 4));
      return;
    }
    case GL_CURRENT_PROGRAM:
    case GL_FRAMEBUFFER_BINDING:
    case GL_RENDERBUFFER_BINDING:
    case GL_ARRAY_BUFFER_BINDING:
    case GL_ELEMENT_ARRAY_BUFFER_BINDING:
    case GL_TEXTURE_BINDING_2D:
    case GL_VERTEX_ARRAY_BINDING: {
      GLint id = 0;
      glGetIntegerv(pname, &id);
      info.GetReturnValue().Set(wrap_gl_handle(iso, ctx, static_cast<GLuint>(id)));
      return;
    }
    default: {
      GLint v = 0;
      glGetIntegerv(pname, &v);
      info.GetReturnValue().Set(v8::Integer::New(iso, v));
      return;
    }
  }
}

// --- Buffers & VAOs ---

void gl_create_buffer(const v8::FunctionCallbackInfo<v8::Value>& info) {
  GLuint id = 0;
  glGenBuffers(1, &id);
  info.GetReturnValue().Set(wrap_gl_handle(info.GetIsolate(), info.GetIsolate()->GetCurrentContext(), id));
}
void gl_delete_buffer(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  const GLuint id = unwrap_gl_handle(iso, iso->GetCurrentContext(), info.Length() >= 1 ? info[0] : v8::Local<v8::Value>());
  if (id) glDeleteBuffers(1, &id);
}
void gl_bind_buffer(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  glBindBuffer(arg_u32(ctx, info, 0), unwrap_gl_handle(iso, ctx, info.Length() >= 2 ? info[1] : v8::Local<v8::Value>()));
}
void gl_buffer_data(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  if (info.Length() < 3) return;
  const GLenum target = arg_u32(ctx, info, 0);
  const GLenum usage = arg_u32(ctx, info, 2);
  if (info[1]->IsNumber()) {
    const auto size = static_cast<GLsizeiptr>(info[1]->NumberValue(ctx).FromMaybe(0.0));
    glBufferData(target, size, nullptr, usage);
    return;
  }
  const std::uint8_t* ptr = nullptr;
  std::size_t len = 0;
  if (extract_v8_bytes(info[1], ptr, len)) {
    std::size_t elem_size = 1;
    if (info[1]->IsFloat32Array() || info[1]->IsInt32Array() || info[1]->IsUint32Array()) elem_size = 4;
    else if (info[1]->IsUint16Array() || info[1]->IsInt16Array()) elem_size = 2;
    const std::size_t src_off = info.Length() >= 4 ? static_cast<std::size_t>(std::max(0, arg_i32(ctx, info, 3))) * elem_size : 0;
    const std::size_t byte_len = (info.Length() >= 5 && arg_i32(ctx, info, 4) > 0)
                                     ? std::min(len - std::min(len, src_off), static_cast<std::size_t>(arg_i32(ctx, info, 4)) * elem_size)
                                     : (len - std::min(len, src_off));
    glBufferData(target, static_cast<GLsizeiptr>(byte_len), ptr + std::min(len, src_off), usage);
  }
}
void gl_buffer_sub_data(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  if (info.Length() < 3) return;
  const GLenum target = arg_u32(ctx, info, 0);
  const auto dst_offset = static_cast<GLintptr>(info[1]->NumberValue(ctx).FromMaybe(0.0));
  const std::uint8_t* ptr = nullptr;
  std::size_t len = 0;
  if (extract_v8_bytes(info[2], ptr, len) && ptr) {
    std::size_t elem_size = 1;
    if (info[2]->IsFloat32Array() || info[2]->IsInt32Array() || info[2]->IsUint32Array()) elem_size = 4;
    else if (info[2]->IsUint16Array() || info[2]->IsInt16Array()) elem_size = 2;
    const std::size_t src_off = info.Length() >= 4 ? static_cast<std::size_t>(std::max(0, arg_i32(ctx, info, 3))) * elem_size : 0;
    const std::size_t byte_len = (info.Length() >= 5 && arg_i32(ctx, info, 4) > 0)
                                     ? std::min(len - std::min(len, src_off), static_cast<std::size_t>(arg_i32(ctx, info, 4)) * elem_size)
                                     : (len - std::min(len, src_off));
    glBufferSubData(target, dst_offset, static_cast<GLsizeiptr>(byte_len), ptr + std::min(len, src_off));
  }
}

void gl_create_vao(const v8::FunctionCallbackInfo<v8::Value>& info) {
  GLuint id = 0;
  glGenVertexArrays(1, &id);
  info.GetReturnValue().Set(wrap_gl_handle(info.GetIsolate(), info.GetIsolate()->GetCurrentContext(), id));
}
void gl_delete_vao(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  const GLuint id = unwrap_gl_handle(iso, iso->GetCurrentContext(), info.Length() >= 1 ? info[0] : v8::Local<v8::Value>());
  if (id) glDeleteVertexArrays(1, &id);
}
void gl_bind_vao(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  glBindVertexArray(unwrap_gl_handle(iso, iso->GetCurrentContext(), info.Length() >= 1 ? info[0] : v8::Local<v8::Value>()));
}
void gl_is_vao(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  const GLuint id = unwrap_gl_handle(iso, iso->GetCurrentContext(), info.Length() >= 1 ? info[0] : v8::Local<v8::Value>());
  info.GetReturnValue().Set(v8::Boolean::New(iso, id != 0 && glIsVertexArray(id) == GL_TRUE));
}

void gl_enable_vertex_attrib(const v8::FunctionCallbackInfo<v8::Value>& info) {
  glEnableVertexAttribArray(arg_u32(info.GetIsolate()->GetCurrentContext(), info, 0));
}
void gl_disable_vertex_attrib(const v8::FunctionCallbackInfo<v8::Value>& info) {
  glDisableVertexAttribArray(arg_u32(info.GetIsolate()->GetCurrentContext(), info, 0));
}
void gl_vertex_attrib_pointer(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  const auto offset = static_cast<std::uintptr_t>(info.Length() >= 6 ? info[5]->NumberValue(ctx).FromMaybe(0.0) : 0.0);
  glVertexAttribPointer(
      arg_u32(ctx, info, 0),
      arg_i32(ctx, info, 1),
      arg_u32(ctx, info, 2),
      arg_bool(iso, info, 3),
      arg_i32(ctx, info, 4),
      reinterpret_cast<const void*>(offset));
}
void gl_vertex_attrib_ipointer(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  const auto offset = static_cast<std::uintptr_t>(info.Length() >= 5 ? info[4]->NumberValue(ctx).FromMaybe(0.0) : 0.0);
  glVertexAttribIPointer(
      arg_u32(ctx, info, 0),
      arg_i32(ctx, info, 1),
      arg_u32(ctx, info, 2),
      arg_i32(ctx, info, 3),
      reinterpret_cast<const void*>(offset));
}
void gl_vertex_attrib_divisor(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glVertexAttribDivisor(arg_u32(ctx, info, 0), arg_u32(ctx, info, 1));
}
void gl_vertex_attrib_4f(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glVertexAttrib4f(arg_u32(ctx, info, 0), arg_f32(ctx, info, 1), arg_f32(ctx, info, 2), arg_f32(ctx, info, 3), arg_f32(ctx, info, 4, 1.0f));
}

// --- Shaders & Programs ---

void gl_create_shader(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  info.GetReturnValue().Set(wrap_gl_handle(iso, ctx, glCreateShader(arg_u32(ctx, info, 0))));
}
void gl_delete_shader(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  const GLuint id = unwrap_gl_handle(iso, iso->GetCurrentContext(), info.Length() >= 1 ? info[0] : v8::Local<v8::Value>());
  if (id) glDeleteShader(id);
}
void gl_shader_source(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  if (info.Length() < 2) return;
  const GLuint id = unwrap_gl_handle(iso, ctx, info[0]);
  const std::string src = v8_str(iso, info[1]);
  const char* ptr = src.c_str();
  const GLint len = static_cast<GLint>(src.size());
  glShaderSource(id, 1, &ptr, &len);
}
void gl_compile_shader(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  glCompileShader(unwrap_gl_handle(iso, iso->GetCurrentContext(), info.Length() >= 1 ? info[0] : v8::Local<v8::Value>()));
}
void gl_get_shader_parameter(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  const GLuint id = unwrap_gl_handle(iso, ctx, info.Length() >= 1 ? info[0] : v8::Local<v8::Value>());
  const GLenum pname = arg_u32(ctx, info, 1);
  GLint v = 0;
  glGetShaderiv(id, pname, &v);
  if (pname == GL_DELETE_STATUS || pname == GL_COMPILE_STATUS) {
    info.GetReturnValue().Set(v8::Boolean::New(iso, v != 0));
  } else {
    info.GetReturnValue().Set(v8::Integer::New(iso, v));
  }
}
void gl_get_shader_info_log(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  const GLuint id = unwrap_gl_handle(iso, iso->GetCurrentContext(), info.Length() >= 1 ? info[0] : v8::Local<v8::Value>());
  GLint len = 0;
  glGetShaderiv(id, GL_INFO_LOG_LENGTH, &len);
  if (len <= 1) {
    info.GetReturnValue().Set(v8::String::Empty(iso));
    return;
  }
  std::string buf(static_cast<std::size_t>(len), '\0');
  GLsizei actual = 0;
  glGetShaderInfoLog(id, len, &actual, buf.data());
  buf.resize(static_cast<std::size_t>(std::max(0, actual)));
  info.GetReturnValue().Set(to_v8_str(iso, buf));
}

void gl_create_program(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  info.GetReturnValue().Set(wrap_gl_handle(iso, iso->GetCurrentContext(), glCreateProgram()));
}
void gl_delete_program(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  const GLuint id = unwrap_gl_handle(iso, iso->GetCurrentContext(), info.Length() >= 1 ? info[0] : v8::Local<v8::Value>());
  if (id) glDeleteProgram(id);
}
void gl_attach_shader(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  if (info.Length() < 2) return;
  glAttachShader(unwrap_gl_handle(iso, ctx, info[0]), unwrap_gl_handle(iso, ctx, info[1]));
}
void gl_detach_shader(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  if (info.Length() < 2) return;
  glDetachShader(unwrap_gl_handle(iso, ctx, info[0]), unwrap_gl_handle(iso, ctx, info[1]));
}
void gl_link_program(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  glLinkProgram(unwrap_gl_handle(iso, iso->GetCurrentContext(), info.Length() >= 1 ? info[0] : v8::Local<v8::Value>()));
}
void gl_validate_program(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  glValidateProgram(unwrap_gl_handle(iso, iso->GetCurrentContext(), info.Length() >= 1 ? info[0] : v8::Local<v8::Value>()));
}
void gl_use_program(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  glUseProgram(unwrap_gl_handle(iso, iso->GetCurrentContext(), info.Length() >= 1 ? info[0] : v8::Local<v8::Value>()));
}
void gl_get_program_parameter(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  const GLuint id = unwrap_gl_handle(iso, ctx, info.Length() >= 1 ? info[0] : v8::Local<v8::Value>());
  const GLenum pname = arg_u32(ctx, info, 1);
  GLint v = 0;
  glGetProgramiv(id, pname, &v);
  if (pname == GL_DELETE_STATUS || pname == GL_LINK_STATUS || pname == GL_VALIDATE_STATUS) {
    info.GetReturnValue().Set(v8::Boolean::New(iso, v != 0));
  } else {
    info.GetReturnValue().Set(v8::Integer::New(iso, v));
  }
}
void gl_get_program_info_log(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  const GLuint id = unwrap_gl_handle(iso, iso->GetCurrentContext(), info.Length() >= 1 ? info[0] : v8::Local<v8::Value>());
  GLint len = 0;
  glGetProgramiv(id, GL_INFO_LOG_LENGTH, &len);
  if (len <= 1) {
    info.GetReturnValue().Set(v8::String::Empty(iso));
    return;
  }
  std::string buf(static_cast<std::size_t>(len), '\0');
  GLsizei actual = 0;
  glGetProgramInfoLog(id, len, &actual, buf.data());
  buf.resize(static_cast<std::size_t>(std::max(0, actual)));
  info.GetReturnValue().Set(to_v8_str(iso, buf));
}
void gl_bind_attrib_location(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  if (info.Length() < 3) return;
  const std::string name = v8_str(iso, info[2]);
  glBindAttribLocation(unwrap_gl_handle(iso, ctx, info[0]), arg_u32(ctx, info, 1), name.c_str());
}
void gl_get_attrib_location(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  if (info.Length() < 2) {
    info.GetReturnValue().Set(v8::Integer::New(iso, -1));
    return;
  }
  const std::string name = v8_str(iso, info[1]);
  info.GetReturnValue().Set(v8::Integer::New(iso, glGetAttribLocation(unwrap_gl_handle(iso, ctx, info[0]), name.c_str())));
}
void gl_get_uniform_location(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  if (info.Length() < 2) {
    info.GetReturnValue().SetNull();
    return;
  }
  const std::string name = v8_str(iso, info[1]);
  const GLint loc = glGetUniformLocation(unwrap_gl_handle(iso, ctx, info[0]), name.c_str());
  info.GetReturnValue().Set(wrap_uniform_loc(iso, ctx, loc));
}
void gl_get_active_attrib(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  char name[256] = {};
  GLsizei len = 0;
  GLint size = 0;
  GLenum type = 0;
  glGetActiveAttrib(unwrap_gl_handle(iso, ctx, info[0]), arg_u32(ctx, info, 1), sizeof(name), &len, &size, &type, name);
  auto obj = v8::Object::New(iso);
  (void)obj->Set(ctx, to_v8_str(iso, "name"), to_v8_str(iso, std::string_view(name, static_cast<std::size_t>(std::max(0, len)))));
  (void)obj->Set(ctx, to_v8_str(iso, "size"), v8::Integer::New(iso, size));
  (void)obj->Set(ctx, to_v8_str(iso, "type"), v8::Integer::NewFromUnsigned(iso, type));
  info.GetReturnValue().Set(obj);
}
void gl_get_active_uniform(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  char name[256] = {};
  GLsizei len = 0;
  GLint size = 0;
  GLenum type = 0;
  glGetActiveUniform(unwrap_gl_handle(iso, ctx, info[0]), arg_u32(ctx, info, 1), sizeof(name), &len, &size, &type, name);
  auto obj = v8::Object::New(iso);
  (void)obj->Set(ctx, to_v8_str(iso, "name"), to_v8_str(iso, std::string_view(name, static_cast<std::size_t>(std::max(0, len)))));
  (void)obj->Set(ctx, to_v8_str(iso, "size"), v8::Integer::New(iso, size));
  (void)obj->Set(ctx, to_v8_str(iso, "type"), v8::Integer::NewFromUnsigned(iso, type));
  info.GetReturnValue().Set(obj);
}

// --- Uniforms ---

void gl_uniform1i(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  const GLint loc = unwrap_uniform_loc(iso, ctx, info[0]);
  if (loc < 0) return;
  const GLint v = (info.Length() >= 2 && info[1]->IsBoolean()) ? (info[1]->BooleanValue(iso) ? 1 : 0) : arg_i32(ctx, info, 1);
  glUniform1i(loc, v);
}
void gl_uniform2i(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  const GLint loc = unwrap_uniform_loc(iso, ctx, info[0]);
  if (loc >= 0) glUniform2i(loc, arg_i32(ctx, info, 1), arg_i32(ctx, info, 2));
}
void gl_uniform3i(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  const GLint loc = unwrap_uniform_loc(iso, ctx, info[0]);
  if (loc >= 0) glUniform3i(loc, arg_i32(ctx, info, 1), arg_i32(ctx, info, 2), arg_i32(ctx, info, 3));
}
void gl_uniform4i(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  const GLint loc = unwrap_uniform_loc(iso, ctx, info[0]);
  if (loc >= 0) glUniform4i(loc, arg_i32(ctx, info, 1), arg_i32(ctx, info, 2), arg_i32(ctx, info, 3), arg_i32(ctx, info, 4));
}
void gl_uniform1f(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  const GLint loc = unwrap_uniform_loc(iso, ctx, info[0]);
  if (loc >= 0) glUniform1f(loc, arg_f32(ctx, info, 1));
}
void gl_uniform2f(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  const GLint loc = unwrap_uniform_loc(iso, ctx, info[0]);
  if (loc >= 0) glUniform2f(loc, arg_f32(ctx, info, 1), arg_f32(ctx, info, 2));
}
void gl_uniform3f(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  const GLint loc = unwrap_uniform_loc(iso, ctx, info[0]);
  if (loc >= 0) glUniform3f(loc, arg_f32(ctx, info, 1), arg_f32(ctx, info, 2), arg_f32(ctx, info, 3));
}
void gl_uniform4f(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  const GLint loc = unwrap_uniform_loc(iso, ctx, info[0]);
  if (loc >= 0) glUniform4f(loc, arg_f32(ctx, info, 1), arg_f32(ctx, info, 2), arg_f32(ctx, info, 3), arg_f32(ctx, info, 4));
}

template <int N>
void gl_uniform_fv(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  if (info.Length() < 2) return;
  const GLint loc = unwrap_uniform_loc(iso, ctx, info[0]);
  if (loc < 0) return;
  if (info[1]->IsFloat32Array()) {
    auto arr = info[1].As<v8::Float32Array>();
    const std::size_t n = arr->Length();
    if (n < static_cast<std::size_t>(N)) return;
    auto store = arr->Buffer()->GetBackingStore();
    if (!store || !store->Data()) return;
    const auto* ptr = reinterpret_cast<const GLfloat*>(static_cast<const std::uint8_t*>(store->Data()) + arr->ByteOffset());
    const GLsizei count = static_cast<GLsizei>(n / N);
    if constexpr (N == 1) glUniform1fv(loc, count, ptr);
    else if constexpr (N == 2) glUniform2fv(loc, count, ptr);
    else if constexpr (N == 3) glUniform3fv(loc, count, ptr);
    else glUniform4fv(loc, count, ptr);
    return;
  }
  std::vector<GLfloat> vals;
  if (!read_float_array(iso, ctx, info[1], vals) || vals.size() < static_cast<std::size_t>(N)) return;
  const GLsizei count = static_cast<GLsizei>(vals.size() / N);
  if constexpr (N == 1) glUniform1fv(loc, count, vals.data());
  else if constexpr (N == 2) glUniform2fv(loc, count, vals.data());
  else if constexpr (N == 3) glUniform3fv(loc, count, vals.data());
  else glUniform4fv(loc, count, vals.data());
}

template <int N>
void gl_uniform_iv(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  if (info.Length() < 2) return;
  const GLint loc = unwrap_uniform_loc(iso, ctx, info[0]);
  if (loc < 0) return;
  if (info[1]->IsInt32Array()) {
    auto arr = info[1].As<v8::Int32Array>();
    const std::size_t n = arr->Length();
    if (n < static_cast<std::size_t>(N)) return;
    auto store = arr->Buffer()->GetBackingStore();
    if (!store || !store->Data()) return;
    const auto* ptr = reinterpret_cast<const GLint*>(static_cast<const std::uint8_t*>(store->Data()) + arr->ByteOffset());
    const GLsizei count = static_cast<GLsizei>(n / N);
    if constexpr (N == 1) glUniform1iv(loc, count, ptr);
    else if constexpr (N == 2) glUniform2iv(loc, count, ptr);
    else if constexpr (N == 3) glUniform3iv(loc, count, ptr);
    else glUniform4iv(loc, count, ptr);
    return;
  }
  std::vector<GLint> vals;
  if (!read_int_array(iso, ctx, info[1], vals) || vals.size() < static_cast<std::size_t>(N)) return;
  const GLsizei count = static_cast<GLsizei>(vals.size() / N);
  if constexpr (N == 1) glUniform1iv(loc, count, vals.data());
  else if constexpr (N == 2) glUniform2iv(loc, count, vals.data());
  else if constexpr (N == 3) glUniform3iv(loc, count, vals.data());
  else glUniform4iv(loc, count, vals.data());
}

template <int Dim>
void gl_uniform_matrix_fv(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  if (info.Length() < 3) return;
  const GLint loc = unwrap_uniform_loc(iso, ctx, info[0]);
  if (loc < 0) return;
  const GLboolean transpose = arg_bool(iso, info, 1);
  constexpr std::size_t kStride = static_cast<std::size_t>(Dim * Dim);
  if (info[2]->IsFloat32Array()) {
    auto arr = info[2].As<v8::Float32Array>();
    const std::size_t n = arr->Length();
    if (n < kStride) return;
    auto store = arr->Buffer()->GetBackingStore();
    if (!store || !store->Data()) return;
    const auto* ptr = reinterpret_cast<const GLfloat*>(static_cast<const std::uint8_t*>(store->Data()) + arr->ByteOffset());
    const GLsizei count = static_cast<GLsizei>(n / kStride);
    if constexpr (Dim == 2) glUniformMatrix2fv(loc, count, transpose, ptr);
    else if constexpr (Dim == 3) glUniformMatrix3fv(loc, count, transpose, ptr);
    else glUniformMatrix4fv(loc, count, transpose, ptr);
    return;
  }
  std::vector<GLfloat> vals;
  if (!read_float_array(iso, ctx, info[2], vals) || vals.size() < kStride) return;
  const GLsizei count = static_cast<GLsizei>(vals.size() / kStride);
  if constexpr (Dim == 2) glUniformMatrix2fv(loc, count, transpose, vals.data());
  else if constexpr (Dim == 3) glUniformMatrix3fv(loc, count, transpose, vals.data());
  else glUniformMatrix4fv(loc, count, transpose, vals.data());
}

// --- Textures & Zero-Copy nxrpgUploadImage ---

void gl_create_texture(const v8::FunctionCallbackInfo<v8::Value>& info) {
  GLuint id = 0;
  glGenTextures(1, &id);
  info.GetReturnValue().Set(wrap_gl_handle(info.GetIsolate(), info.GetIsolate()->GetCurrentContext(), id));
}
void gl_delete_texture(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto* rt = runtime_from_isolate(iso);
  const GLuint id = unwrap_gl_handle(iso, iso->GetCurrentContext(), info.Length() >= 1 ? info[0] : v8::Local<v8::Value>());
  if (id) {
    if (rt) {
      rt->gl_tex_last_serial.erase(id);
      rt->gl_tex_dims.erase(id);
      for (auto& slot : rt->gl_bound_tex2d_units) {
        if (slot == id) slot = 0;
      }
    }
    glDeleteTextures(1, &id);
  }
}
void gl_active_texture(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto* rt = runtime_from_isolate(iso);
  const GLenum unit = arg_u32(iso->GetCurrentContext(), info, 0, GL_TEXTURE0);
  glActiveTexture(unit);
  if (rt && unit >= GL_TEXTURE0 && unit < GL_TEXTURE0 + 32) {
    rt->gl_active_tex_unit = static_cast<std::uint32_t>(unit - GL_TEXTURE0);
  }
}
void gl_bind_texture(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);
  const GLenum target = arg_u32(ctx, info, 0);
  const GLuint id = unwrap_gl_handle(iso, ctx, info.Length() >= 2 ? info[1] : v8::Local<v8::Value>());
  glBindTexture(target, id);
  if (rt && target == GL_TEXTURE_2D) {
    rt->gl_bound_tex2d_units[rt->gl_active_tex_unit & 31u] = id;
  }
}
void gl_tex_parameteri(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glTexParameteri(arg_u32(ctx, info, 0), arg_u32(ctx, info, 1), arg_i32(ctx, info, 2));
}
void gl_tex_parameterf(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glTexParameterf(arg_u32(ctx, info, 0), arg_u32(ctx, info, 1), arg_f32(ctx, info, 2));
}
void gl_generate_mipmap(const v8::FunctionCallbackInfo<v8::Value>& info) {
  glGenerateMipmap(arg_u32(info.GetIsolate()->GetCurrentContext(), info, 0));
}
void gl_tex_storage_2d(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);
  const GLenum target = arg_u32(ctx, info, 0);
  const GLsizei w = arg_i32(ctx, info, 3);
  const GLsizei h = arg_i32(ctx, info, 4);
  glTexStorage2D(target, arg_i32(ctx, info, 1), arg_u32(ctx, info, 2), w, h);
  if (rt && target == GL_TEXTURE_2D) {
    GLint bound = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
    if (bound > 0) {
      rt->gl_tex_dims[static_cast<std::uint32_t>(bound)] = {
          static_cast<std::uint32_t>(std::max(0, w)), static_cast<std::uint32_t>(std::max(0, h))};
      rt->gl_tex_last_serial.erase(static_cast<std::uint32_t>(bound));
    }
  }
}
void gl_copy_tex_sub_image_2d(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glCopyTexSubImage2D(
      arg_u32(ctx, info, 0), arg_i32(ctx, info, 1), arg_i32(ctx, info, 2), arg_i32(ctx, info, 3),
      arg_i32(ctx, info, 4), arg_i32(ctx, info, 5), arg_i32(ctx, info, 6), arg_i32(ctx, info, 7));
}

void gl_nxrpg_upload_image(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);
  if (!rt || info.Length() < 1) {
    info.GetReturnValue().Set(v8::Integer::New(iso, 0));
    return;
  }
  const std::uint32_t tex_id = current_bound_tex2d(rt);
  if (tex_id == 0) {
    info.GetReturnValue().Set(v8::Integer::New(iso, 0));
    return;
  }
  NativePixelView view{};
  if (!extract_native_pixel_view(rt, iso, ctx, info[0], view) || !view.pixels || view.width == 0 || view.height == 0) {
    info.GetReturnValue().Set(v8::Integer::New(iso, 0));
    return;
  }
  const bool sub = (info.Length() >= 2) && info[1]->BooleanValue(iso);
  const auto dim_it = rt->gl_tex_dims.find(tex_id);
  const bool exact_size_match =
      (dim_it != rt->gl_tex_dims.end() && dim_it->second.width == view.width && dim_it->second.height == view.height);
  const auto it = rt->gl_tex_last_serial.find(tex_id);
  if (sub && exact_size_match && it != rt->gl_tex_last_serial.end() && view.serial != 0 && it->second == view.serial) {
    info.GetReturnValue().Set(v8::Integer::New(iso, 3));  // Skipped unchanged
    return;
  }

  // Dirty-region partial sub-upload fast path for mutable OffscreenCanvas surfaces
  const bool can_partial = sub && exact_size_match && view.canvas_rec && view.canvas_rec->dirty_valid &&
                           !rt->gl_unpack_flip_y && rt->gl_unpack_premultiply &&
                           it != rt->gl_tex_last_serial.end();
  if (can_partial) {
    const std::uint32_t dx0 = view.canvas_rec->dirty_x0;
    const std::uint32_t dy0 = view.canvas_rec->dirty_y0;
    const std::uint32_t dw = view.canvas_rec->dirty_x1 - dx0;
    const std::uint32_t dh = view.canvas_rec->dirty_y1 - dy0;
    if (dw > 0 && dh > 0 && (dw < view.width || dh < view.height)) {
      glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
      glPixelStorei(GL_UNPACK_ROW_LENGTH, static_cast<GLint>(view.width));
      glPixelStorei(GL_UNPACK_SKIP_PIXELS, static_cast<GLint>(dx0));
      glPixelStorei(GL_UNPACK_SKIP_ROWS, static_cast<GLint>(dy0));
      glTexSubImage2D(GL_TEXTURE_2D, 0,
                      static_cast<GLint>(dx0), static_cast<GLint>(dy0),
                      static_cast<GLsizei>(dw), static_cast<GLsizei>(dh),
                      GL_RGBA, GL_UNSIGNED_BYTE, view.pixels);
      glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
      glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
      glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
      const std::uint64_t full_bytes = static_cast<std::uint64_t>(view.width) * view.height * 4u;
      const std::uint64_t sub_bytes = static_cast<std::uint64_t>(dw) * dh * 4u;
      ++rt->gl_partial_uploads;
      if (full_bytes > sub_bytes) rt->gl_saved_row_bytes += (full_bytes - sub_bytes);
      view.canvas_rec->clear_dirty();
      rt->gl_tex_last_serial[tex_id] = view.serial;
      info.GetReturnValue().Set(v8::Integer::New(iso, 1));
      return;
    }
  }

  const std::uint8_t* pixels = prepare_rgba8_upload(rt, view.pixels, view.width, view.height, view.stride_bytes, view.is_premultiplied);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  if (sub) {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0,
                    static_cast<GLsizei>(view.width), static_cast<GLsizei>(view.height),
                    GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    if (exact_size_match) {
      rt->gl_tex_last_serial[tex_id] = view.serial;
      if (view.canvas_rec) view.canvas_rec->clear_dirty();
    } else {
      rt->gl_tex_last_serial.erase(tex_id);
    }
  } else {
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA,
                 static_cast<GLsizei>(view.width), static_cast<GLsizei>(view.height),
                 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    rt->gl_tex_dims[tex_id] = {view.width, view.height};
    rt->gl_tex_last_serial[tex_id] = view.serial;
    if (view.canvas_rec) view.canvas_rec->clear_dirty();
  }
  info.GetReturnValue().Set(v8::Integer::New(iso, view.is_static_image ? 2 : 1));
}

void gl_tex_image_2d(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);
  if (!rt) return;

  auto record_tex2d = [&](GLenum target, std::uint32_t w, std::uint32_t h, std::uint64_t serial) {
    if (target != GL_TEXTURE_2D) return;
    const std::uint32_t tex_id = current_bound_tex2d(rt);
    if (tex_id == 0) return;
    rt->gl_tex_dims[tex_id] = {w, h};
    if (serial != 0) rt->gl_tex_last_serial[tex_id] = serial;
    else rt->gl_tex_last_serial.erase(tex_id);
  };

  if (info.Length() == 6) {
    const GLenum target = arg_u32(ctx, info, 0);
    const GLint level = arg_i32(ctx, info, 1);
    const GLint internal = arg_i32(ctx, info, 2);
    const GLenum format = arg_u32(ctx, info, 3);
    const GLenum type = arg_u32(ctx, info, 4);
    NativePixelView view{};
    if (extract_native_pixel_view(rt, iso, ctx, info[5], view) && view.pixels) {
      const std::uint8_t* px = prepare_rgba8_upload(rt, view.pixels, view.width, view.height, view.stride_bytes, view.is_premultiplied);
      glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
      glTexImage2D(target, level, internal, static_cast<GLsizei>(view.width), static_cast<GLsizei>(view.height), 0, format, type, px);
      if (level == 0) record_tex2d(target, view.width, view.height, view.serial);
    }
    return;
  }

  if (info.Length() >= 9) {
    const GLenum target = arg_u32(ctx, info, 0);
    const GLint level = arg_i32(ctx, info, 1);
    const GLint internal = arg_i32(ctx, info, 2);
    const GLsizei w = arg_i32(ctx, info, 3);
    const GLsizei h = arg_i32(ctx, info, 4);
    const GLint border = arg_i32(ctx, info, 5);
    const GLenum format = arg_u32(ctx, info, 6);
    const GLenum type = arg_u32(ctx, info, 7);
    if (info[8]->IsNull() || info[8]->IsUndefined()) {
      glTexImage2D(target, level, internal, w, h, border, format, type, nullptr);
      if (level == 0) record_tex2d(target, static_cast<std::uint32_t>(std::max(0, w)), static_cast<std::uint32_t>(std::max(0, h)), 0);
      return;
    }
    const std::uint8_t* ptr = nullptr;
    std::size_t len = 0;
    if (extract_v8_bytes(info[8], ptr, len)) {
      const std::uint8_t* upload_ptr = ptr;
      if (format == GL_RGBA && type == GL_UNSIGNED_BYTE && w > 0 && h > 0 &&
          len >= static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u) {
        upload_ptr = prepare_rgba8_upload(rt, ptr, static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), static_cast<std::uint32_t>(w) * 4u);
      }
      glTexImage2D(target, level, internal, w, h, border, format, type, upload_ptr);
      if (level == 0) record_tex2d(target, static_cast<std::uint32_t>(std::max(0, w)), static_cast<std::uint32_t>(std::max(0, h)), 0);
      return;
    }
    NativePixelView view{};
    if (extract_native_pixel_view(rt, iso, ctx, info[8], view) && view.pixels) {
      const std::uint8_t* px = prepare_rgba8_upload(rt, view.pixels, view.width, view.height, view.stride_bytes, view.is_premultiplied);
      glTexImage2D(target, level, internal, static_cast<GLsizei>(view.width), static_cast<GLsizei>(view.height), 0, format, type, px);
      if (level == 0) record_tex2d(target, view.width, view.height, view.serial);
    }
  }
}

void gl_tex_sub_image_2d(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);
  if (!rt) return;

  auto invalidate_serial = [&](GLenum target) {
    if (target != GL_TEXTURE_2D) return;
    const std::uint32_t tex_id = current_bound_tex2d(rt);
    if (tex_id != 0) rt->gl_tex_last_serial.erase(tex_id);
  };

  if (info.Length() == 7) {
    const GLenum target = arg_u32(ctx, info, 0);
    const GLint level = arg_i32(ctx, info, 1);
    const GLint xoff = arg_i32(ctx, info, 2);
    const GLint yoff = arg_i32(ctx, info, 3);
    const GLenum format = arg_u32(ctx, info, 4);
    const GLenum type = arg_u32(ctx, info, 5);
    NativePixelView view{};
    if (extract_native_pixel_view(rt, iso, ctx, info[6], view) && view.pixels) {
      const std::uint8_t* px = prepare_rgba8_upload(rt, view.pixels, view.width, view.height, view.stride_bytes, view.is_premultiplied);
      glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
      glTexSubImage2D(target, level, xoff, yoff, static_cast<GLsizei>(view.width), static_cast<GLsizei>(view.height), format, type, px);
      invalidate_serial(target);
    }
    return;
  }

  if (info.Length() >= 9) {
    const GLenum target = arg_u32(ctx, info, 0);
    const GLint level = arg_i32(ctx, info, 1);
    const GLint xoff = arg_i32(ctx, info, 2);
    const GLint yoff = arg_i32(ctx, info, 3);
    const GLsizei w = arg_i32(ctx, info, 4);
    const GLsizei h = arg_i32(ctx, info, 5);
    const GLenum format = arg_u32(ctx, info, 6);
    const GLenum type = arg_u32(ctx, info, 7);
    const std::uint8_t* ptr = nullptr;
    std::size_t len = 0;
    if (extract_v8_bytes(info[8], ptr, len) && ptr) {
      const std::uint8_t* upload_ptr = ptr;
      if (format == GL_RGBA && type == GL_UNSIGNED_BYTE && w > 0 && h > 0 &&
          len >= static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u) {
        upload_ptr = prepare_rgba8_upload(rt, ptr, static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), static_cast<std::uint32_t>(w) * 4u);
      }
      glTexSubImage2D(target, level, xoff, yoff, w, h, format, type, upload_ptr);
      invalidate_serial(target);
      return;
    }
    NativePixelView view{};
    if (extract_native_pixel_view(rt, iso, ctx, info[8], view) && view.pixels) {
      const std::uint8_t* px = prepare_rgba8_upload(rt, view.pixels, view.width, view.height, view.stride_bytes, view.is_premultiplied);
      glTexSubImage2D(target, level, xoff, yoff, static_cast<GLsizei>(view.width), static_cast<GLsizei>(view.height), format, type, px);
      invalidate_serial(target);
    }
  }
}

// --- Framebuffers & Renderbuffers ---

void gl_create_framebuffer(const v8::FunctionCallbackInfo<v8::Value>& info) {
  GLuint id = 0;
  glGenFramebuffers(1, &id);
  info.GetReturnValue().Set(wrap_gl_handle(info.GetIsolate(), info.GetIsolate()->GetCurrentContext(), id));
}
void gl_delete_framebuffer(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto* rt = runtime_from_isolate(iso);
  const GLuint id = unwrap_gl_handle(iso, iso->GetCurrentContext(), info.Length() >= 1 ? info[0] : v8::Local<v8::Value>());
  if (id) {
    if (rt && rt->gl_bound_fbo == id) rt->gl_bound_fbo = 0;
    glDeleteFramebuffers(1, &id);
  }
}
void gl_bind_framebuffer(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);
  const GLenum target = arg_u32(ctx, info, 0);
  const GLuint id = unwrap_gl_handle(iso, ctx, info.Length() >= 2 ? info[1] : v8::Local<v8::Value>());
  glBindFramebuffer(target, id);
  if (rt && (target == GL_FRAMEBUFFER || target == GL_DRAW_FRAMEBUFFER)) {
    rt->gl_bound_fbo = id;
  }
}
void gl_framebuffer_texture_2d(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  glFramebufferTexture2D(
      arg_u32(ctx, info, 0), arg_u32(ctx, info, 1), arg_u32(ctx, info, 2),
      unwrap_gl_handle(iso, ctx, info.Length() >= 4 ? info[3] : v8::Local<v8::Value>()),
      arg_i32(ctx, info, 4));
}
void gl_framebuffer_renderbuffer(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  glFramebufferRenderbuffer(
      arg_u32(ctx, info, 0), arg_u32(ctx, info, 1), arg_u32(ctx, info, 2),
      unwrap_gl_handle(iso, ctx, info.Length() >= 4 ? info[3] : v8::Local<v8::Value>()));
}
void gl_check_framebuffer_status(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  info.GetReturnValue().Set(v8::Integer::NewFromUnsigned(iso, glCheckFramebufferStatus(arg_u32(iso->GetCurrentContext(), info, 0))));
}
void gl_create_renderbuffer(const v8::FunctionCallbackInfo<v8::Value>& info) {
  GLuint id = 0;
  glGenRenderbuffers(1, &id);
  info.GetReturnValue().Set(wrap_gl_handle(info.GetIsolate(), info.GetIsolate()->GetCurrentContext(), id));
}
void gl_delete_renderbuffer(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  const GLuint id = unwrap_gl_handle(iso, iso->GetCurrentContext(), info.Length() >= 1 ? info[0] : v8::Local<v8::Value>());
  if (id) glDeleteRenderbuffers(1, &id);
}
void gl_bind_renderbuffer(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  glBindRenderbuffer(arg_u32(ctx, info, 0), unwrap_gl_handle(iso, ctx, info.Length() >= 2 ? info[1] : v8::Local<v8::Value>()));
}
void gl_renderbuffer_storage(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glRenderbufferStorage(arg_u32(ctx, info, 0), arg_u32(ctx, info, 1), arg_i32(ctx, info, 2), arg_i32(ctx, info, 3));
}
void gl_renderbuffer_storage_ms(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glRenderbufferStorageMultisample(arg_u32(ctx, info, 0), arg_i32(ctx, info, 1), arg_u32(ctx, info, 2), arg_i32(ctx, info, 3), arg_i32(ctx, info, 4));
}
void gl_blit_framebuffer(const v8::FunctionCallbackInfo<v8::Value>& info) {
  auto ctx = info.GetIsolate()->GetCurrentContext();
  glBlitFramebuffer(
      arg_i32(ctx, info, 0), arg_i32(ctx, info, 1), arg_i32(ctx, info, 2), arg_i32(ctx, info, 3),
      arg_i32(ctx, info, 4), arg_i32(ctx, info, 5), arg_i32(ctx, info, 6), arg_i32(ctx, info, 7),
      arg_u32(ctx, info, 8), arg_u32(ctx, info, 9));
}
void gl_read_pixels(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  if (info.Length() < 7 || !info[6]->IsArrayBufferView()) return;
  auto view = info[6].As<v8::ArrayBufferView>();
  auto store = view->Buffer()->GetBackingStore();
  if (!store) return;
  void* dst = static_cast<std::uint8_t*>(store->Data()) + view->ByteOffset();
  glReadPixels(arg_i32(ctx, info, 0), arg_i32(ctx, info, 1), arg_i32(ctx, info, 2), arg_i32(ctx, info, 3),
               arg_u32(ctx, info, 4), arg_u32(ctx, info, 5), dst);
}

// --- Draw Calls ---

void gl_draw_arrays(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);
  glDrawArrays(arg_u32(ctx, info, 0), arg_i32(ctx, info, 1), arg_i32(ctx, info, 2));
  if (rt && rt->gl_bound_fbo == 0) rt->drew_this_frame = true;
}
void gl_draw_elements(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);
  const auto offset = static_cast<std::uintptr_t>(info.Length() >= 4 ? info[3]->NumberValue(ctx).FromMaybe(0.0) : 0.0);
  glDrawElements(arg_u32(ctx, info, 0), arg_i32(ctx, info, 1), arg_u32(ctx, info, 2), reinterpret_cast<const void*>(offset));
  if (rt && rt->gl_bound_fbo == 0) rt->drew_this_frame = true;
}
void gl_draw_arrays_instanced(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);
  glDrawArraysInstanced(arg_u32(ctx, info, 0), arg_i32(ctx, info, 1), arg_i32(ctx, info, 2), arg_i32(ctx, info, 3));
  if (rt && rt->gl_bound_fbo == 0) rt->drew_this_frame = true;
}
void gl_draw_elements_instanced(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  auto* rt = runtime_from_isolate(iso);
  const auto offset = static_cast<std::uintptr_t>(info.Length() >= 4 ? info[3]->NumberValue(ctx).FromMaybe(0.0) : 0.0);
  glDrawElementsInstanced(arg_u32(ctx, info, 0), arg_i32(ctx, info, 1), arg_u32(ctx, info, 2),
                          reinterpret_cast<const void*>(offset), arg_i32(ctx, info, 4));
  if (rt && rt->gl_bound_fbo == 0) rt->drew_this_frame = true;
}
void gl_draw_buffers(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  std::vector<GLint> bufs;
  if (!info.Length() || !read_int_array(iso, ctx, info[0], bufs) || bufs.empty()) return;
  std::vector<GLenum> enums(bufs.begin(), bufs.end());
  glDrawBuffers(static_cast<GLsizei>(enums.size()), enums.data());
}

// --- Extensions ---

void gl_noop(const v8::FunctionCallbackInfo<v8::Value>&) {}

void gl_get_supported_extensions(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  static constexpr const char* kExts[] = {
      "OES_vertex_array_object",
      "ANGLE_instanced_arrays",
      "OES_element_index_uint",
      "OES_standard_derivatives",
      "OES_texture_float",
      "OES_texture_float_linear",
      "OES_texture_half_float",
      "OES_texture_half_float_linear",
      "EXT_blend_minmax",
      "EXT_color_buffer_float",
      "WEBGL_depth_texture",
      "WEBGL_draw_buffers",
      "WEBGL_lose_context",
  };
  auto arr = v8::Array::New(iso, static_cast<int>(std::size(kExts)));
  for (std::size_t i = 0; i < std::size(kExts); ++i) {
    (void)arr->Set(ctx, static_cast<std::uint32_t>(i), to_v8_str(iso, kExts[i]));
  }
  info.GetReturnValue().Set(arr);
}

void gl_get_extension(const v8::FunctionCallbackInfo<v8::Value>& info) {
  v8::Isolate* iso = info.GetIsolate();
  auto ctx = iso->GetCurrentContext();
  if (info.Length() < 1) {
    info.GetReturnValue().SetNull();
    return;
  }
  const std::string name = v8_str(iso, info[0]);
  if (name == "OES_vertex_array_object") {
    auto ext = v8::Object::New(iso);
    (void)ext->Set(ctx, to_v8_str(iso, "VERTEX_ARRAY_BINDING_OES"), v8::Integer::NewFromUnsigned(iso, GL_VERTEX_ARRAY_BINDING));
    set_fn(iso, ctx, ext, "createVertexArrayOES", gl_create_vao);
    set_fn(iso, ctx, ext, "deleteVertexArrayOES", gl_delete_vao);
    set_fn(iso, ctx, ext, "isVertexArrayOES", gl_is_vao);
    set_fn(iso, ctx, ext, "bindVertexArrayOES", gl_bind_vao);
    info.GetReturnValue().Set(ext);
    return;
  }
  if (name == "ANGLE_instanced_arrays") {
    auto ext = v8::Object::New(iso);
    (void)ext->Set(ctx, to_v8_str(iso, "VERTEX_ATTRIB_ARRAY_DIVISOR_ANGLE"), v8::Integer::NewFromUnsigned(iso, GL_VERTEX_ATTRIB_ARRAY_DIVISOR));
    set_fn(iso, ctx, ext, "drawArraysInstancedANGLE", gl_draw_arrays_instanced);
    set_fn(iso, ctx, ext, "drawElementsInstancedANGLE", gl_draw_elements_instanced);
    set_fn(iso, ctx, ext, "vertexAttribDivisorANGLE", gl_vertex_attrib_divisor);
    info.GetReturnValue().Set(ext);
    return;
  }
  if (name == "WEBGL_lose_context") {
    auto ext = v8::Object::New(iso);
    set_fn(iso, ctx, ext, "loseContext", gl_noop);
    set_fn(iso, ctx, ext, "restoreContext", gl_noop);
    info.GetReturnValue().Set(ext);
    return;
  }
  if (name == "EXT_blend_minmax") {
    auto ext = v8::Object::New(iso);
    (void)ext->Set(ctx, to_v8_str(iso, "MIN_EXT"), v8::Integer::NewFromUnsigned(iso, GL_MIN));
    (void)ext->Set(ctx, to_v8_str(iso, "MAX_EXT"), v8::Integer::NewFromUnsigned(iso, GL_MAX));
    info.GetReturnValue().Set(ext);
    return;
  }
  if (name == "OES_texture_half_float") {
    auto ext = v8::Object::New(iso);
    (void)ext->Set(ctx, to_v8_str(iso, "HALF_FLOAT_OES"), v8::Integer::NewFromUnsigned(iso, 0x8D61));
    info.GetReturnValue().Set(ext);
    return;
  }
  if (name == "WEBGL_depth_texture") {
    auto ext = v8::Object::New(iso);
    (void)ext->Set(ctx, to_v8_str(iso, "UNSIGNED_INT_24_8_WEBGL"), v8::Integer::NewFromUnsigned(iso, GL_UNSIGNED_INT_24_8));
    info.GetReturnValue().Set(ext);
    return;
  }
  if (name == "WEBGL_draw_buffers") {
    auto ext = v8::Object::New(iso);
    set_fn(iso, ctx, ext, "drawBuffersWEBGL", gl_draw_buffers);
    (void)ext->Set(ctx, to_v8_str(iso, "COLOR_ATTACHMENT0_WEBGL"), v8::Integer::NewFromUnsigned(iso, GL_COLOR_ATTACHMENT0));
    (void)ext->Set(ctx, to_v8_str(iso, "MAX_DRAW_BUFFERS_WEBGL"), v8::Integer::NewFromUnsigned(iso, GL_MAX_DRAW_BUFFERS));
    info.GetReturnValue().Set(ext);
    return;
  }
  if (name == "OES_element_index_uint" || name == "OES_standard_derivatives" ||
      name == "OES_texture_float" || name == "OES_texture_float_linear" ||
      name == "OES_texture_half_float_linear" || name == "EXT_color_buffer_float") {
    info.GetReturnValue().Set(v8::Object::New(iso));
    return;
  }
  info.GetReturnValue().SetNull();
}

void define_gl_constants(v8::Isolate* iso, v8::Local<v8::Context> ctx, v8::Local<v8::Object> obj) {
  struct ConstDef {
    const char* name;
    std::uint32_t value;
  };
  static constexpr ConstDef kConsts[] = {
      {"DEPTH_BUFFER_BIT", GL_DEPTH_BUFFER_BIT},
      {"STENCIL_BUFFER_BIT", GL_STENCIL_BUFFER_BIT},
      {"COLOR_BUFFER_BIT", GL_COLOR_BUFFER_BIT},
      {"POINTS", GL_POINTS},
      {"LINES", GL_LINES},
      {"LINE_LOOP", GL_LINE_LOOP},
      {"LINE_STRIP", GL_LINE_STRIP},
      {"TRIANGLES", GL_TRIANGLES},
      {"TRIANGLE_STRIP", GL_TRIANGLE_STRIP},
      {"TRIANGLE_FAN", GL_TRIANGLE_FAN},
      {"ZERO", GL_ZERO},
      {"ONE", GL_ONE},
      {"SRC_COLOR", GL_SRC_COLOR},
      {"ONE_MINUS_SRC_COLOR", GL_ONE_MINUS_SRC_COLOR},
      {"SRC_ALPHA", GL_SRC_ALPHA},
      {"ONE_MINUS_SRC_ALPHA", GL_ONE_MINUS_SRC_ALPHA},
      {"DST_ALPHA", GL_DST_ALPHA},
      {"ONE_MINUS_DST_ALPHA", GL_ONE_MINUS_DST_ALPHA},
      {"DST_COLOR", GL_DST_COLOR},
      {"ONE_MINUS_DST_COLOR", GL_ONE_MINUS_DST_COLOR},
      {"SRC_ALPHA_SATURATE", GL_SRC_ALPHA_SATURATE},
      {"FUNC_ADD", GL_FUNC_ADD},
      {"BLEND_EQUATION", GL_BLEND_EQUATION},
      {"BLEND_EQUATION_RGB", GL_BLEND_EQUATION_RGB},
      {"BLEND_EQUATION_ALPHA", GL_BLEND_EQUATION_ALPHA},
      {"FUNC_SUBTRACT", GL_FUNC_SUBTRACT},
      {"FUNC_REVERSE_SUBTRACT", GL_FUNC_REVERSE_SUBTRACT},
      {"BLEND_DST_RGB", GL_BLEND_DST_RGB},
      {"BLEND_SRC_RGB", GL_BLEND_SRC_RGB},
      {"BLEND_DST_ALPHA", GL_BLEND_DST_ALPHA},
      {"BLEND_SRC_ALPHA", GL_BLEND_SRC_ALPHA},
      {"CONSTANT_COLOR", GL_CONSTANT_COLOR},
      {"ONE_MINUS_CONSTANT_COLOR", GL_ONE_MINUS_CONSTANT_COLOR},
      {"CONSTANT_ALPHA", GL_CONSTANT_ALPHA},
      {"ONE_MINUS_CONSTANT_ALPHA", GL_ONE_MINUS_CONSTANT_ALPHA},
      {"BLEND_COLOR", GL_BLEND_COLOR},
      {"ARRAY_BUFFER", GL_ARRAY_BUFFER},
      {"ELEMENT_ARRAY_BUFFER", GL_ELEMENT_ARRAY_BUFFER},
      {"ARRAY_BUFFER_BINDING", GL_ARRAY_BUFFER_BINDING},
      {"ELEMENT_ARRAY_BUFFER_BINDING", GL_ELEMENT_ARRAY_BUFFER_BINDING},
      {"STREAM_DRAW", GL_STREAM_DRAW},
      {"STATIC_DRAW", GL_STATIC_DRAW},
      {"DYNAMIC_DRAW", GL_DYNAMIC_DRAW},
      {"BUFFER_SIZE", GL_BUFFER_SIZE},
      {"BUFFER_USAGE", GL_BUFFER_USAGE},
      {"FRONT", GL_FRONT},
      {"BACK", GL_BACK},
      {"FRONT_AND_BACK", GL_FRONT_AND_BACK},
      {"CULL_FACE", GL_CULL_FACE},
      {"BLEND", GL_BLEND},
      {"DITHER", GL_DITHER},
      {"STENCIL_TEST", GL_STENCIL_TEST},
      {"DEPTH_TEST", GL_DEPTH_TEST},
      {"SCISSOR_TEST", GL_SCISSOR_TEST},
      {"POLYGON_OFFSET_FILL", GL_POLYGON_OFFSET_FILL},
      {"SAMPLE_ALPHA_TO_COVERAGE", GL_SAMPLE_ALPHA_TO_COVERAGE},
      {"SAMPLE_COVERAGE", GL_SAMPLE_COVERAGE},
      {"NO_ERROR", GL_NO_ERROR},
      {"INVALID_ENUM", GL_INVALID_ENUM},
      {"INVALID_VALUE", GL_INVALID_VALUE},
      {"INVALID_OPERATION", GL_INVALID_OPERATION},
      {"OUT_OF_MEMORY", GL_OUT_OF_MEMORY},
      {"CW", GL_CW},
      {"CCW", GL_CCW},
      {"LINE_WIDTH", GL_LINE_WIDTH},
      {"ALIASED_POINT_SIZE_RANGE", GL_ALIASED_POINT_SIZE_RANGE},
      {"ALIASED_LINE_WIDTH_RANGE", GL_ALIASED_LINE_WIDTH_RANGE},
      {"CULL_FACE_MODE", GL_CULL_FACE_MODE},
      {"FRONT_FACE", GL_FRONT_FACE},
      {"DEPTH_RANGE", GL_DEPTH_RANGE},
      {"DEPTH_WRITEMASK", GL_DEPTH_WRITEMASK},
      {"DEPTH_CLEAR_VALUE", GL_DEPTH_CLEAR_VALUE},
      {"DEPTH_FUNC", GL_DEPTH_FUNC},
      {"STENCIL_CLEAR_VALUE", GL_STENCIL_CLEAR_VALUE},
      {"STENCIL_FUNC", GL_STENCIL_FUNC},
      {"STENCIL_FAIL", GL_STENCIL_FAIL},
      {"STENCIL_PASS_DEPTH_FAIL", GL_STENCIL_PASS_DEPTH_FAIL},
      {"STENCIL_PASS_DEPTH_PASS", GL_STENCIL_PASS_DEPTH_PASS},
      {"STENCIL_REF", GL_STENCIL_REF},
      {"STENCIL_VALUE_MASK", GL_STENCIL_VALUE_MASK},
      {"STENCIL_WRITEMASK", GL_STENCIL_WRITEMASK},
      {"VIEWPORT", GL_VIEWPORT},
      {"SCISSOR_BOX", GL_SCISSOR_BOX},
      {"COLOR_CLEAR_VALUE", GL_COLOR_CLEAR_VALUE},
      {"COLOR_WRITEMASK", GL_COLOR_WRITEMASK},
      {"UNPACK_ALIGNMENT", GL_UNPACK_ALIGNMENT},
      {"PACK_ALIGNMENT", GL_PACK_ALIGNMENT},
      {"MAX_TEXTURE_SIZE", GL_MAX_TEXTURE_SIZE},
      {"MAX_VIEWPORT_DIMS", GL_MAX_VIEWPORT_DIMS},
      {"SUBPIXEL_BITS", GL_SUBPIXEL_BITS},
      {"RED_BITS", GL_RED_BITS},
      {"GREEN_BITS", GL_GREEN_BITS},
      {"BLUE_BITS", GL_BLUE_BITS},
      {"ALPHA_BITS", GL_ALPHA_BITS},
      {"DEPTH_BITS", GL_DEPTH_BITS},
      {"STENCIL_BITS", GL_STENCIL_BITS},
      {"TEXTURE_2D", GL_TEXTURE_2D},
      {"TEXTURE_CUBE_MAP", GL_TEXTURE_CUBE_MAP},
      {"TEXTURE_BINDING_2D", GL_TEXTURE_BINDING_2D},
      {"TEXTURE_CUBE_MAP_POSITIVE_X", GL_TEXTURE_CUBE_MAP_POSITIVE_X},
      {"MAX_CUBE_MAP_TEXTURE_SIZE", GL_MAX_CUBE_MAP_TEXTURE_SIZE},
      {"DONT_CARE", GL_DONT_CARE},
      {"FASTEST", GL_FASTEST},
      {"NICEST", GL_NICEST},
      {"GENERATE_MIPMAP_HINT", GL_GENERATE_MIPMAP_HINT},
      {"BYTE", GL_BYTE},
      {"UNSIGNED_BYTE", GL_UNSIGNED_BYTE},
      {"SHORT", GL_SHORT},
      {"UNSIGNED_SHORT", GL_UNSIGNED_SHORT},
      {"INT", GL_INT},
      {"UNSIGNED_INT", GL_UNSIGNED_INT},
      {"FLOAT", GL_FLOAT},
      {"HALF_FLOAT", GL_HALF_FLOAT},
      {"DEPTH_COMPONENT", GL_DEPTH_COMPONENT},
      {"ALPHA", GL_ALPHA},
      {"RGB", GL_RGB},
      {"RGBA", GL_RGBA},
      {"LUMINANCE", GL_LUMINANCE},
      {"LUMINANCE_ALPHA", GL_LUMINANCE_ALPHA},
      {"UNSIGNED_SHORT_4_4_4_4", GL_UNSIGNED_SHORT_4_4_4_4},
      {"UNSIGNED_SHORT_5_5_5_1", GL_UNSIGNED_SHORT_5_5_5_1},
      {"UNSIGNED_SHORT_5_6_5", GL_UNSIGNED_SHORT_5_6_5},
      {"FRAGMENT_SHADER", GL_FRAGMENT_SHADER},
      {"VERTEX_SHADER", GL_VERTEX_SHADER},
      {"MAX_VERTEX_ATTRIBS", GL_MAX_VERTEX_ATTRIBS},
      {"MAX_VERTEX_UNIFORM_VECTORS", GL_MAX_VERTEX_UNIFORM_VECTORS},
      {"MAX_VARYING_VECTORS", GL_MAX_VARYING_VECTORS},
      {"MAX_COMBINED_TEXTURE_IMAGE_UNITS", GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS},
      {"MAX_VERTEX_TEXTURE_IMAGE_UNITS", GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS},
      {"MAX_TEXTURE_IMAGE_UNITS", GL_MAX_TEXTURE_IMAGE_UNITS},
      {"MAX_FRAGMENT_UNIFORM_VECTORS", GL_MAX_FRAGMENT_UNIFORM_VECTORS},
      {"SHADER_TYPE", GL_SHADER_TYPE},
      {"DELETE_STATUS", GL_DELETE_STATUS},
      {"LINK_STATUS", GL_LINK_STATUS},
      {"VALIDATE_STATUS", GL_VALIDATE_STATUS},
      {"ATTACHED_SHADERS", GL_ATTACHED_SHADERS},
      {"ACTIVE_UNIFORMS", GL_ACTIVE_UNIFORMS},
      {"ACTIVE_ATTRIBUTES", GL_ACTIVE_ATTRIBUTES},
      {"SHADING_LANGUAGE_VERSION", GL_SHADING_LANGUAGE_VERSION},
      {"CURRENT_PROGRAM", GL_CURRENT_PROGRAM},
      {"NEVER", GL_NEVER},
      {"LESS", GL_LESS},
      {"EQUAL", GL_EQUAL},
      {"LEQUAL", GL_LEQUAL},
      {"GREATER", GL_GREATER},
      {"NOTEQUAL", GL_NOTEQUAL},
      {"GEQUAL", GL_GEQUAL},
      {"ALWAYS", GL_ALWAYS},
      {"KEEP", GL_KEEP},
      {"REPLACE", GL_REPLACE},
      {"INCR", GL_INCR},
      {"DECR", GL_DECR},
      {"INVERT", GL_INVERT},
      {"INCR_WRAP", GL_INCR_WRAP},
      {"DECR_WRAP", GL_DECR_WRAP},
      {"VENDOR", GL_VENDOR},
      {"RENDERER", GL_RENDERER},
      {"VERSION", GL_VERSION},
      {"NEAREST", GL_NEAREST},
      {"LINEAR", GL_LINEAR},
      {"NEAREST_MIPMAP_NEAREST", GL_NEAREST_MIPMAP_NEAREST},
      {"LINEAR_MIPMAP_NEAREST", GL_LINEAR_MIPMAP_NEAREST},
      {"NEAREST_MIPMAP_LINEAR", GL_NEAREST_MIPMAP_LINEAR},
      {"LINEAR_MIPMAP_LINEAR", GL_LINEAR_MIPMAP_LINEAR},
      {"TEXTURE_MAG_FILTER", GL_TEXTURE_MAG_FILTER},
      {"TEXTURE_MIN_FILTER", GL_TEXTURE_MIN_FILTER},
      {"TEXTURE_WRAP_S", GL_TEXTURE_WRAP_S},
      {"TEXTURE_WRAP_T", GL_TEXTURE_WRAP_T},
      {"TEXTURE", GL_TEXTURE},
      {"TEXTURE0", GL_TEXTURE0},
      {"TEXTURE1", GL_TEXTURE1},
      {"TEXTURE2", GL_TEXTURE2},
      {"TEXTURE3", GL_TEXTURE3},
      {"TEXTURE4", GL_TEXTURE4},
      {"TEXTURE5", GL_TEXTURE5},
      {"TEXTURE6", GL_TEXTURE6},
      {"TEXTURE7", GL_TEXTURE7},
      {"TEXTURE8", GL_TEXTURE8},
      {"TEXTURE9", GL_TEXTURE9},
      {"TEXTURE10", GL_TEXTURE10},
      {"TEXTURE11", GL_TEXTURE11},
      {"TEXTURE12", GL_TEXTURE12},
      {"TEXTURE13", GL_TEXTURE13},
      {"TEXTURE14", GL_TEXTURE14},
      {"TEXTURE15", GL_TEXTURE15},
      {"TEXTURE16", GL_TEXTURE16},
      {"TEXTURE17", GL_TEXTURE17},
      {"TEXTURE18", GL_TEXTURE18},
      {"TEXTURE19", GL_TEXTURE19},
      {"TEXTURE20", GL_TEXTURE20},
      {"TEXTURE21", GL_TEXTURE21},
      {"TEXTURE22", GL_TEXTURE22},
      {"TEXTURE23", GL_TEXTURE23},
      {"TEXTURE24", GL_TEXTURE24},
      {"TEXTURE25", GL_TEXTURE25},
      {"TEXTURE26", GL_TEXTURE26},
      {"TEXTURE27", GL_TEXTURE27},
      {"TEXTURE28", GL_TEXTURE28},
      {"TEXTURE29", GL_TEXTURE29},
      {"TEXTURE30", GL_TEXTURE30},
      {"TEXTURE31", GL_TEXTURE31},
      {"ACTIVE_TEXTURE", GL_ACTIVE_TEXTURE},
      {"REPEAT", GL_REPEAT},
      {"CLAMP_TO_EDGE", GL_CLAMP_TO_EDGE},
      {"MIRRORED_REPEAT", GL_MIRRORED_REPEAT},
      {"FLOAT_VEC2", GL_FLOAT_VEC2},
      {"FLOAT_VEC3", GL_FLOAT_VEC3},
      {"FLOAT_VEC4", GL_FLOAT_VEC4},
      {"INT_VEC2", GL_INT_VEC2},
      {"INT_VEC3", GL_INT_VEC3},
      {"INT_VEC4", GL_INT_VEC4},
      {"BOOL", GL_BOOL},
      {"BOOL_VEC2", GL_BOOL_VEC2},
      {"BOOL_VEC3", GL_BOOL_VEC3},
      {"BOOL_VEC4", GL_BOOL_VEC4},
      {"FLOAT_MAT2", GL_FLOAT_MAT2},
      {"FLOAT_MAT3", GL_FLOAT_MAT3},
      {"FLOAT_MAT4", GL_FLOAT_MAT4},
      {"SAMPLER_2D", GL_SAMPLER_2D},
      {"SAMPLER_CUBE", GL_SAMPLER_CUBE},
      {"COMPILE_STATUS", GL_COMPILE_STATUS},
      {"LOW_FLOAT", GL_LOW_FLOAT},
      {"MEDIUM_FLOAT", GL_MEDIUM_FLOAT},
      {"HIGH_FLOAT", GL_HIGH_FLOAT},
      {"LOW_INT", GL_LOW_INT},
      {"MEDIUM_INT", GL_MEDIUM_INT},
      {"HIGH_INT", GL_HIGH_INT},
      {"FRAMEBUFFER", GL_FRAMEBUFFER},
      {"READ_FRAMEBUFFER", GL_READ_FRAMEBUFFER},
      {"DRAW_FRAMEBUFFER", GL_DRAW_FRAMEBUFFER},
      {"RENDERBUFFER", GL_RENDERBUFFER},
      {"RGBA4", GL_RGBA4},
      {"RGB5_A1", GL_RGB5_A1},
      {"RGB565", GL_RGB565},
      {"RGBA8", GL_RGBA8},
      {"RGB8", GL_RGB8},
      {"DEPTH_COMPONENT16", GL_DEPTH_COMPONENT16},
      {"DEPTH_COMPONENT24", GL_DEPTH_COMPONENT24},
      {"STENCIL_INDEX8", GL_STENCIL_INDEX8},
      {"DEPTH_STENCIL", GL_DEPTH_STENCIL},
      {"DEPTH24_STENCIL8", GL_DEPTH24_STENCIL8},
      {"COLOR_ATTACHMENT0", GL_COLOR_ATTACHMENT0},
      {"DEPTH_ATTACHMENT", GL_DEPTH_ATTACHMENT},
      {"STENCIL_ATTACHMENT", GL_STENCIL_ATTACHMENT},
      {"DEPTH_STENCIL_ATTACHMENT", GL_DEPTH_STENCIL_ATTACHMENT},
      {"NONE", GL_NONE},
      {"FRAMEBUFFER_COMPLETE", GL_FRAMEBUFFER_COMPLETE},
      {"FRAMEBUFFER_INCOMPLETE_ATTACHMENT", GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT},
      {"FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT", GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT},
      {"FRAMEBUFFER_UNSUPPORTED", GL_FRAMEBUFFER_UNSUPPORTED},
      {"FRAMEBUFFER_BINDING", GL_FRAMEBUFFER_BINDING},
      {"RENDERBUFFER_BINDING", GL_RENDERBUFFER_BINDING},
      {"MAX_RENDERBUFFER_SIZE", GL_MAX_RENDERBUFFER_SIZE},
      {"INVALID_FRAMEBUFFER_OPERATION", GL_INVALID_FRAMEBUFFER_OPERATION},
      {"VERTEX_ARRAY_BINDING", GL_VERTEX_ARRAY_BINDING},
      {"MIN", GL_MIN},
      {"MAX", GL_MAX},
      {"RED", GL_RED},
      {"RG", GL_RG},
      {"R8", GL_R8},
      {"RG8", GL_RG8},
      {"RGBA16F", GL_RGBA16F},
      {"RGBA32F", GL_RGBA32F},
      {"MAX_SAMPLES", GL_MAX_SAMPLES},
      {"MAX_DRAW_BUFFERS", GL_MAX_DRAW_BUFFERS},
      {"MAX_COLOR_ATTACHMENTS", GL_MAX_COLOR_ATTACHMENTS},
      {"UNPACK_ROW_LENGTH", GL_UNPACK_ROW_LENGTH},
      {"UNPACK_SKIP_ROWS", GL_UNPACK_SKIP_ROWS},
      {"UNPACK_SKIP_PIXELS", GL_UNPACK_SKIP_PIXELS},
      {"UNPACK_FLIP_Y_WEBGL", kUnpackFlipYWebGL},
      {"UNPACK_PREMULTIPLY_ALPHA_WEBGL", kUnpackPremultiplyAlphaWebGL},
      {"UNPACK_COLORSPACE_CONVERSION_WEBGL", kUnpackColorspaceConversionWebGL},
      {"BROWSER_DEFAULT_WEBGL", 0x9244},
      {"CONTEXT_LOST_WEBGL", 0x9242},
  };
  for (const auto& c : kConsts) {
    (void)obj->Set(ctx, to_v8_str(iso, c.name), v8::Integer::NewFromUnsigned(iso, c.value));
  }
}

}  // namespace

void install_webgl2_globals(
    WebGameRuntime::Impl*,
    v8::Isolate* iso,
    v8::Local<v8::Context> ctx,
    v8::Local<v8::Object> global) {
  v8::Local<v8::Function> ctor;
  if (v8::Function::New(ctx, gl_noop).ToLocal(&ctor)) {
    define_gl_constants(iso, ctx, ctor);
    v8::Local<v8::Value> proto_val;
    if (ctor->Get(ctx, to_v8_str(iso, "prototype")).ToLocal(&proto_val) && proto_val->IsObject()) {
      define_gl_constants(iso, ctx, proto_val.As<v8::Object>());
    }
    (void)global->Set(ctx, to_v8_str(iso, "WebGL2RenderingContext"), ctor);
    (void)global->Set(ctx, to_v8_str(iso, "WebGLRenderingContext"), ctor);
  }
}

v8::Local<v8::Object> create_webgl2_context_object(
    WebGameRuntime::Impl*,
    v8::Isolate* iso,
    v8::Local<v8::Context> ctx) {
  auto gl = v8::Object::New(iso);

  // Set prototype to WebGL2RenderingContext.prototype so `gl instanceof WebGL2RenderingContext` is true
  v8::Local<v8::Value> ctor_val;
  if (ctx->Global()->Get(ctx, to_v8_str(iso, "WebGL2RenderingContext")).ToLocal(&ctor_val) && ctor_val->IsObject()) {
    v8::Local<v8::Value> proto_val;
    if (ctor_val.As<v8::Object>()->Get(ctx, to_v8_str(iso, "prototype")).ToLocal(&proto_val) && proto_val->IsObject()) {
      (void)gl->SetPrototypeV2(ctx, proto_val);
    }
  }

  define_gl_constants(iso, ctx, gl);
  (void)gl->Set(ctx, to_v8_str(iso, "drawingBufferWidth"), v8::Integer::New(iso, 1280));
  (void)gl->Set(ctx, to_v8_str(iso, "drawingBufferHeight"), v8::Integer::New(iso, 720));
  v8::Local<v8::Value> scr;
  if (ctx->Global()->Get(ctx, to_v8_str(iso, "screen")).ToLocal(&scr)) {
    (void)gl->Set(ctx, to_v8_str(iso, "canvas"), scr);
  }

  // State / Pipeline
  set_fn(iso, ctx, gl, "viewport", gl_viewport);
  set_fn(iso, ctx, gl, "scissor", gl_scissor);
  set_fn(iso, ctx, gl, "clearColor", gl_clear_color);
  set_fn(iso, ctx, gl, "clearDepth", gl_clear_depth);
  set_fn(iso, ctx, gl, "clearStencil", gl_clear_stencil);
  set_fn(iso, ctx, gl, "clear", gl_clear);
  set_fn(iso, ctx, gl, "enable", gl_enable);
  set_fn(iso, ctx, gl, "disable", gl_disable);
  set_fn(iso, ctx, gl, "isEnabled", gl_is_enabled);
  set_fn(iso, ctx, gl, "blendFunc", gl_blend_func);
  set_fn(iso, ctx, gl, "blendFuncSeparate", gl_blend_func_separate);
  set_fn(iso, ctx, gl, "blendEquation", gl_blend_equation);
  set_fn(iso, ctx, gl, "blendEquationSeparate", gl_blend_equation_separate);
  set_fn(iso, ctx, gl, "blendColor", gl_blend_color);
  set_fn(iso, ctx, gl, "colorMask", gl_color_mask);
  set_fn(iso, ctx, gl, "depthMask", gl_depth_mask);
  set_fn(iso, ctx, gl, "depthFunc", gl_depth_func);
  set_fn(iso, ctx, gl, "depthRange", gl_depth_range);
  set_fn(iso, ctx, gl, "cullFace", gl_cull_face);
  set_fn(iso, ctx, gl, "frontFace", gl_front_face);
  set_fn(iso, ctx, gl, "lineWidth", gl_line_width);
  set_fn(iso, ctx, gl, "polygonOffset", gl_polygon_offset);
  set_fn(iso, ctx, gl, "stencilFunc", gl_stencil_func);
  set_fn(iso, ctx, gl, "stencilFuncSeparate", gl_stencil_func_separate);
  set_fn(iso, ctx, gl, "stencilMask", gl_stencil_mask);
  set_fn(iso, ctx, gl, "stencilMaskSeparate", gl_stencil_mask_separate);
  set_fn(iso, ctx, gl, "stencilOp", gl_stencil_op);
  set_fn(iso, ctx, gl, "stencilOpSeparate", gl_stencil_op_separate);
  set_fn(iso, ctx, gl, "pixelStorei", gl_pixel_storei);
  set_fn(iso, ctx, gl, "hint", gl_hint);
  set_fn(iso, ctx, gl, "flush", gl_flush);
  set_fn(iso, ctx, gl, "finish", gl_finish);
  set_fn(iso, ctx, gl, "getError", gl_get_error);
  set_fn(iso, ctx, gl, "isContextLost", gl_is_context_lost);
  set_fn(iso, ctx, gl, "isBuffer", gl_is_buffer);
  set_fn(iso, ctx, gl, "isTexture", gl_is_texture);
  set_fn(iso, ctx, gl, "isFramebuffer", gl_is_framebuffer);
  set_fn(iso, ctx, gl, "isRenderbuffer", gl_is_renderbuffer);
  set_fn(iso, ctx, gl, "isProgram", gl_is_program);
  set_fn(iso, ctx, gl, "isShader", gl_is_shader);
  set_fn(iso, ctx, gl, "getTexParameter", gl_get_tex_parameter);
  set_fn(iso, ctx, gl, "getBufferParameter", gl_get_buffer_parameter);
  set_fn(iso, ctx, gl, "sampleCoverage", gl_sample_coverage);
  set_fn(iso, ctx, gl, "getContextAttributes", gl_get_context_attributes);
  set_fn(iso, ctx, gl, "getShaderPrecisionFormat", gl_get_shader_precision_format);
  set_fn(iso, ctx, gl, "getParameter", gl_get_parameter);
  set_fn(iso, ctx, gl, "getExtension", gl_get_extension);
  set_fn(iso, ctx, gl, "getSupportedExtensions", gl_get_supported_extensions);

  // Buffers / VAOs / Vertex Attribs
  set_fn(iso, ctx, gl, "createBuffer", gl_create_buffer);
  set_fn(iso, ctx, gl, "deleteBuffer", gl_delete_buffer);
  set_fn(iso, ctx, gl, "bindBuffer", gl_bind_buffer);
  set_fn(iso, ctx, gl, "bufferData", gl_buffer_data);
  set_fn(iso, ctx, gl, "bufferSubData", gl_buffer_sub_data);
  set_fn(iso, ctx, gl, "createVertexArray", gl_create_vao);
  set_fn(iso, ctx, gl, "deleteVertexArray", gl_delete_vao);
  set_fn(iso, ctx, gl, "bindVertexArray", gl_bind_vao);
  set_fn(iso, ctx, gl, "isVertexArray", gl_is_vao);
  set_fn(iso, ctx, gl, "enableVertexAttribArray", gl_enable_vertex_attrib);
  set_fn(iso, ctx, gl, "disableVertexAttribArray", gl_disable_vertex_attrib);
  set_fn(iso, ctx, gl, "vertexAttribPointer", gl_vertex_attrib_pointer);
  set_fn(iso, ctx, gl, "vertexAttribIPointer", gl_vertex_attrib_ipointer);
  set_fn(iso, ctx, gl, "vertexAttribDivisor", gl_vertex_attrib_divisor);
  set_fn(iso, ctx, gl, "vertexAttrib1f", gl_vertex_attrib_1f);
  set_fn(iso, ctx, gl, "vertexAttrib2f", gl_vertex_attrib_2f);
  set_fn(iso, ctx, gl, "vertexAttrib3f", gl_vertex_attrib_3f);
  set_fn(iso, ctx, gl, "vertexAttrib4f", gl_vertex_attrib_4f);

  // Shaders / Programs / Uniforms
  set_fn(iso, ctx, gl, "createShader", gl_create_shader);
  set_fn(iso, ctx, gl, "deleteShader", gl_delete_shader);
  set_fn(iso, ctx, gl, "shaderSource", gl_shader_source);
  set_fn(iso, ctx, gl, "compileShader", gl_compile_shader);
  set_fn(iso, ctx, gl, "getShaderParameter", gl_get_shader_parameter);
  set_fn(iso, ctx, gl, "getShaderInfoLog", gl_get_shader_info_log);
  set_fn(iso, ctx, gl, "createProgram", gl_create_program);
  set_fn(iso, ctx, gl, "deleteProgram", gl_delete_program);
  set_fn(iso, ctx, gl, "attachShader", gl_attach_shader);
  set_fn(iso, ctx, gl, "detachShader", gl_detach_shader);
  set_fn(iso, ctx, gl, "linkProgram", gl_link_program);
  set_fn(iso, ctx, gl, "validateProgram", gl_validate_program);
  set_fn(iso, ctx, gl, "useProgram", gl_use_program);
  set_fn(iso, ctx, gl, "getProgramParameter", gl_get_program_parameter);
  set_fn(iso, ctx, gl, "getProgramInfoLog", gl_get_program_info_log);
  set_fn(iso, ctx, gl, "bindAttribLocation", gl_bind_attrib_location);
  set_fn(iso, ctx, gl, "getAttribLocation", gl_get_attrib_location);
  set_fn(iso, ctx, gl, "getUniformLocation", gl_get_uniform_location);
  set_fn(iso, ctx, gl, "getActiveAttrib", gl_get_active_attrib);
  set_fn(iso, ctx, gl, "getActiveUniform", gl_get_active_uniform);
  set_fn(iso, ctx, gl, "uniform1i", gl_uniform1i);
  set_fn(iso, ctx, gl, "uniform2i", gl_uniform2i);
  set_fn(iso, ctx, gl, "uniform3i", gl_uniform3i);
  set_fn(iso, ctx, gl, "uniform4i", gl_uniform4i);
  set_fn(iso, ctx, gl, "uniform1f", gl_uniform1f);
  set_fn(iso, ctx, gl, "uniform2f", gl_uniform2f);
  set_fn(iso, ctx, gl, "uniform3f", gl_uniform3f);
  set_fn(iso, ctx, gl, "uniform4f", gl_uniform4f);
  set_fn(iso, ctx, gl, "uniform1fv", gl_uniform_fv<1>);
  set_fn(iso, ctx, gl, "uniform2fv", gl_uniform_fv<2>);
  set_fn(iso, ctx, gl, "uniform3fv", gl_uniform_fv<3>);
  set_fn(iso, ctx, gl, "uniform4fv", gl_uniform_fv<4>);
  set_fn(iso, ctx, gl, "uniform1iv", gl_uniform_iv<1>);
  set_fn(iso, ctx, gl, "uniform2iv", gl_uniform_iv<2>);
  set_fn(iso, ctx, gl, "uniform3iv", gl_uniform_iv<3>);
  set_fn(iso, ctx, gl, "uniform4iv", gl_uniform_iv<4>);
  set_fn(iso, ctx, gl, "uniformMatrix2fv", gl_uniform_matrix_fv<2>);
  set_fn(iso, ctx, gl, "uniformMatrix3fv", gl_uniform_matrix_fv<3>);
  set_fn(iso, ctx, gl, "uniformMatrix4fv", gl_uniform_matrix_fv<4>);

  // Textures & fast upload
  set_fn(iso, ctx, gl, "createTexture", gl_create_texture);
  set_fn(iso, ctx, gl, "deleteTexture", gl_delete_texture);
  set_fn(iso, ctx, gl, "activeTexture", gl_active_texture);
  set_fn(iso, ctx, gl, "bindTexture", gl_bind_texture);
  set_fn(iso, ctx, gl, "texParameteri", gl_tex_parameteri);
  set_fn(iso, ctx, gl, "texParameterf", gl_tex_parameterf);
  set_fn(iso, ctx, gl, "generateMipmap", gl_generate_mipmap);
  set_fn(iso, ctx, gl, "texStorage2D", gl_tex_storage_2d);
  set_fn(iso, ctx, gl, "copyTexSubImage2D", gl_copy_tex_sub_image_2d);
  set_fn(iso, ctx, gl, "texImage2D", gl_tex_image_2d);
  set_fn(iso, ctx, gl, "texSubImage2D", gl_tex_sub_image_2d);
  set_fn(iso, ctx, gl, "nxrpgUploadImage", gl_nxrpg_upload_image);

  // Framebuffers & Renderbuffers
  set_fn(iso, ctx, gl, "createFramebuffer", gl_create_framebuffer);
  set_fn(iso, ctx, gl, "deleteFramebuffer", gl_delete_framebuffer);
  set_fn(iso, ctx, gl, "bindFramebuffer", gl_bind_framebuffer);
  set_fn(iso, ctx, gl, "framebufferTexture2D", gl_framebuffer_texture_2d);
  set_fn(iso, ctx, gl, "framebufferRenderbuffer", gl_framebuffer_renderbuffer);
  set_fn(iso, ctx, gl, "checkFramebufferStatus", gl_check_framebuffer_status);
  set_fn(iso, ctx, gl, "createRenderbuffer", gl_create_renderbuffer);
  set_fn(iso, ctx, gl, "deleteRenderbuffer", gl_delete_renderbuffer);
  set_fn(iso, ctx, gl, "bindRenderbuffer", gl_bind_renderbuffer);
  set_fn(iso, ctx, gl, "renderbufferStorage", gl_renderbuffer_storage);
  set_fn(iso, ctx, gl, "renderbufferStorageMultisample", gl_renderbuffer_storage_ms);
  set_fn(iso, ctx, gl, "blitFramebuffer", gl_blit_framebuffer);
  set_fn(iso, ctx, gl, "readPixels", gl_read_pixels);

  // Draw calls
  set_fn(iso, ctx, gl, "drawArrays", gl_draw_arrays);
  set_fn(iso, ctx, gl, "drawElements", gl_draw_elements);
  set_fn(iso, ctx, gl, "drawArraysInstanced", gl_draw_arrays_instanced);
  set_fn(iso, ctx, gl, "drawElementsInstanced", gl_draw_elements_instanced);
  set_fn(iso, ctx, gl, "drawBuffers", gl_draw_buffers);

  return gl;
}

}  // namespace nxrpg::jsc_mvz
#endif
