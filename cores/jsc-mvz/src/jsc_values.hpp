#pragma once
#include <JavaScriptCore/JavaScript.h>

#include <cmath>
#include <span>
#include <stdexcept>
#include <string>

#include "include/core/SkRect.h"
namespace nxrpg::jsc_mvz::jsc {
using Value = JSValueRef;
struct ScriptError {
  Value value;
};
using Object = JSObjectRef;
using Context = JSContextRef;
using Error = std::runtime_error;
struct Key {
  JSStringRef s;
  explicit Key(const char* text) : s(JSStringCreateWithUTF8CString(text)) {}
  ~Key() { JSStringRelease(s); }
};
inline Value str(Context c, const char* s) {
  return JSValueMakeString(c, Key(s).s);
}
inline Object object(Context c, Value v) {
  if (!v || !JSValueIsObject(c, v)) throw Error("Expected object");
  return JSValueToObject(c, v, nullptr);
}
inline Value get(Context c, Value v, const char* name) {
  Value e = nullptr;
  auto r = JSObjectGetProperty(c, object(c, v), Key(name).s, &e);
  if (e) throw ScriptError{e};
  return r;
}
inline void set(Context c, Object o, const char* name, Value v) {
  Value e = nullptr;
  JSObjectSetProperty(c, o, Key(name).s, v, kJSPropertyAttributeNone, &e);
  if (e) throw ScriptError{e};
}
inline std::string text(Context c, Value v) {
  if (!JSValueIsString(c, v)) throw Error("Expected string");
  auto s = JSValueToStringCopy(c, v, nullptr);
  std::string t(JSStringGetMaximumUTF8CStringSize(s), '\0');
  t.resize(JSStringGetUTF8CString(s, t.data(), t.size()) - 1);
  JSStringRelease(s);
  return t;
}
inline double number(Context c, Value v) {
  if (!JSValueIsNumber(c, v)) throw Error("Expected number");
  double n = JSValueToNumber(c, v, nullptr);
  if (!std::isfinite(n) || std::abs(n) > 2147483647.)
    throw Error("Invalid canvas number");
  return n;
}
struct Args {
  Context c;
  size_t count;
  const Value* args;
  Value operator[](size_t i) const {
    if (i >= count) throw Error("Missing argument");
    return args[i];
  }
  double n(size_t i) const { return number(c, (*this)[i]); }
  std::string s(size_t i) const { return text(c, (*this)[i]); }
  SkRect rect(size_t i) const {
    return SkRect::MakeXYWH(n(i), n(i + 1), n(i + 2), n(i + 3)).makeSorted();
  }
};
// Only borrow these bytes until the next call into JSC. Views may start at a
// nonzero offset.
inline std::span<const uint8_t> bytes(Context c, Value v, bool pixels = false) {
  auto o = object(c, v);
  Value e = nullptr;
  auto type = JSValueGetTypedArrayType(c, v, &e);
  if (e || type == kJSTypedArrayTypeNone ||
      (pixels && type != kJSTypedArrayTypeUint8ClampedArray &&
       type != kJSTypedArrayTypeUint8Array))
    throw Error("Invalid byte view");
  bool ab = type == kJSTypedArrayTypeArrayBuffer;
  size_t size = ab ? JSObjectGetArrayBufferByteLength(c, o, &e)
                   : JSObjectGetTypedArrayByteLength(c, o, &e);
  if (e || !size) throw Error("Empty buffer");
  size_t off = ab ? 0 : JSObjectGetTypedArrayByteOffset(c, o, &e);
  if (e) throw ScriptError{e};
  // Both JSC APIs return the backing base. Keep typed views (including
  // Emscripten subarrays) as views and apply their byte offset exactly once.
  auto ptr = static_cast<uint8_t*>(ab ? JSObjectGetArrayBufferBytesPtr(c, o, &e)
                                     : JSObjectGetTypedArrayBytesPtr(c, o, &e));
  if (e) throw ScriptError{e};
  if (!ptr) throw Error("Detached buffer");
  return {ptr + off, size};
}
}  // namespace nxrpg::jsc_mvz::jsc
