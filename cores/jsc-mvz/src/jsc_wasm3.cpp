#include "jsc_wasm3.hpp"
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#include <wasm3.h>

namespace {
struct String {
  JSStringRef s;
  explicit String(const char *x) : s(JSStringCreateWithUTF8CString(x)) {}
  ~String() { JSStringRelease(s); }
};
JSValueRef fail(JSContextRef c, JSValueRef *e, const std::string &text) {
  String s(text.c_str());
  JSValueRef a = JSValueMakeString(c, s.s);
  *e = JSObjectMakeError(c, 1, &a, nullptr);
  return JSValueMakeUndefined(c);
}
struct Reader {
  const uint8_t *p, *end;
  uint8_t byte() {
    if (p == end)
      throw std::runtime_error("truncated WASM");
    return *p++;
  }
  uint32_t u32() {
    uint32_t n = 0;
    for (int i = 0; i < 5; i++) {
      auto b = byte();
      if (i == 4 && (b & 0xf0))
        throw std::runtime_error("invalid WASM integer");
      n |= uint32_t(b & 127) << (7 * i);
      if (!(b & 128))
        return n;
    }
    throw std::runtime_error("invalid WASM integer");
  }
  std::string str() {
    auto n = u32();
    if (size_t(end - p) < n)
      throw std::runtime_error("truncated WASM name");
    std::string s((const char *)p, n);
    p += n;
    if (s.find('\0') != s.npos)
      throw std::runtime_error("NUL in WASM name unsupported");
    return s;
  }
};
struct Type {
  std::vector<uint8_t> args, ret;
};
struct Import {
  std::string mod, name;
  uint32_t type;
};
struct Export {
  std::string name;
  uint8_t kind;
};
struct Metadata {
  uint32_t pages = 0, tableSize = 0;
  std::vector<Type> types;
  std::vector<Import> imports;
  std::vector<Export> exports;
};
Metadata inspect(const std::vector<uint8_t> &b) {
  if (b.size() < 8 || std::memcmp(b.data(), "\0asm\1\0\0\0", 8))
    throw std::runtime_error("invalid WASM header");
  Metadata m;
  Reader r{b.data() + 8, b.data() + b.size()};
  while (r.p < r.end) {
    auto id = r.byte();
    auto n = r.u32();
    if (size_t(r.end - r.p) < n)
      throw std::runtime_error("truncated WASM section");
    Reader s{r.p, r.p + n};
    r.p += n;
    if (id == 1) {
      auto count = s.u32();
      if (count > 100000)
        throw std::runtime_error("too many WASM types");
      while (count--) {
        if (s.byte() != 0x60)
          throw std::runtime_error("unsupported WASM type");
        Type t;
        auto a = s.u32();
        if (a > 1000)
          throw std::runtime_error("too many WASM parameters");
        while (a--)
          t.args.push_back(s.byte());
        auto z = s.u32();
        if (z > 1)
          throw std::runtime_error("multiple WASM results unsupported");
        while (z--)
          t.ret.push_back(s.byte());
        m.types.push_back(std::move(t));
      }
    }
    if (id == 2) {
      auto count = s.u32();
      if (count > 4096)
        throw std::runtime_error("too many WASM imports");
      while (count--) {
        auto mod = s.str(), name = s.str();
        auto kind = s.byte();
        // wasm3 0.5 leaves a table import descriptor unread. Support only
        // a final, fixed Emscripten function table populated by elements.
        if (kind == 1 && mod == "env" && name == "table" && !count &&
            s.byte() == 0x70) {
          auto limits = s.u32();
          m.tableSize = s.u32();
          if (!m.tableSize || m.tableSize > 65536 || limits > 1 ||
              (limits && s.u32() != m.tableSize))
            throw std::runtime_error("unsupported WASM table limits");
          continue;
        }
        if (kind == 2 && mod == "env" && name == "memory" && !m.pages) {
          auto limits = s.u32();
          m.pages = s.u32();
          if (!m.pages || m.pages > 1024 || limits > 1 ||
              (limits && s.u32() < m.pages))
            throw std::runtime_error("unsupported WASM memory limits");
          continue;
        }
        if (kind != 0)
          throw std::runtime_error("unsupported WASM import " + mod + "." +
                                   name);
        m.imports.push_back({mod, name, s.u32()});
      }
    }
    if ((id == 5 && m.pages) || (id == 4 && m.tableSize))
      throw std::runtime_error("multiple WASM memories or tables unsupported");
    if (id == 5) {
      if (s.u32() != 1)
        throw std::runtime_error("expected one WASM memory");
      const auto flags = s.u32(), initial = s.u32();
      if (flags > 1 || initial > 1024 || (flags && s.u32() < initial))
        throw std::runtime_error("unsupported WASM memory limits");
    }
    if (id == 7) {
      auto count = s.u32();
      if (count > 100000)
        throw std::runtime_error("too many WASM exports");
      while (count--) {
        auto name = s.str();
        auto kind = s.byte();
        s.u32();
        m.exports.push_back({name, kind});
      }
    }
  }
  return m;
}
char sigtype(uint8_t t) {
  switch (t) {
  case 0x7f:
    return 'i';
  case 0x7d:
    return 'f';
  case 0x7c:
    return 'F';
  default:
    throw std::runtime_error(
        "unsupported WASM numeric type (i64 and reference types unsupported)");
  }
}
struct Root {
  JSContextRef ctx;
  JSValueRef value;
  Root(JSContextRef c, JSValueRef v) : ctx(c), value(v) {
    JSValueProtect(ctx, value);
  }
  ~Root() { JSValueUnprotect(ctx, value); }
};
struct State;
struct ImportData {
  State *state;
  JSObjectRef fn;
  Type type;
};
struct State {
  JSGlobalContextRef ctx;
  IM3Environment env = nullptr;
  IM3Runtime runtime = nullptr;
  IM3Module module = nullptr;
  std::vector<uint8_t> bytes, memoryModule;
  JSObjectRef buffer = nullptr;
  uint32_t size = 0;
  // Never expose a resizable interpreter allocation directly to JS. The
  // initial fixed-memory adapter synchronizes at every guest/host boundary.
  bool sync(bool toJS) {
    if (!buffer)
      return true;
    uint32_t n = 0;
    auto wasm = m3_GetMemory(runtime, &n, 0);
    if (!wasm || n != size ||
        JSObjectGetArrayBufferByteLength(ctx, buffer, nullptr) != n)
      return false;
    auto js = JSObjectGetArrayBufferBytesPtr(ctx, buffer, nullptr);
    if (!js)
      return false;
    if (toJS)
      std::memcpy(js, wasm, n);
    else
      std::memcpy(wasm, js, n);
    return true;
  }
  void createMemory(uint32_t pages) {
    // A tiny module declares one fixed, unexported memory. Loading the
    // importing module on this runtime initializes data segments in place.
    memoryModule = {0, 97, 115, 109, 1, 0, 0, 0, 5, 0, 1, 1};
    for (int i = 0; i < 2; ++i) {
      if (pages >= 128)
        memoryModule.push_back((pages & 127) | 128);
      memoryModule.push_back(pages >= 128 ? pages >> 7 : pages);
    }
    memoryModule[9] = uint8_t(memoryModule.size() - 10);
    IM3Module mem = nullptr;
    if (auto err =
            m3_ParseModule(env, &mem, memoryModule.data(), memoryModule.size()))
      throw std::runtime_error(err);
    if (auto err = m3_LoadModule(runtime, mem)) {
      m3_FreeModule(mem);
      throw std::runtime_error(err);
    }
    size = pages * 65536;
  }
  std::vector<std::unique_ptr<ImportData>> imports;
  JSValueRef pending = nullptr;
  unsigned depth = 0;
  explicit State(JSGlobalContextRef c) : ctx(c) {}
  ~State() {
    if (runtime)
      m3_FreeRuntime(runtime);
    if (env)
      m3_FreeEnvironment(env);
  }
};
struct ExportData {
  std::shared_ptr<State> state;
  IM3Function fn;
};
void finalize(JSObjectRef o) {
  delete static_cast<ExportData *>(JSObjectGetPrivate(o));
}
void setprop(JSContextRef c, JSObjectRef o, const char *name, JSValueRef v,
             JSValueRef *e) {
  String k(name);
  JSObjectSetProperty(c, o, k.s, v, kJSPropertyAttributeNone, e);
}
JSValueRef getprop(JSContextRef c, JSObjectRef o, const char *name,
                   JSValueRef *e) {
  String k(name);
  return JSObjectGetProperty(c, o, k.s, e);
}
double slotread(uint64_t slot, uint8_t type) {
  if (type == 0x7f)
    return int32_t(uint32_t(slot));
  if (type == 0x7d) {
    float f;
    std::memcpy(&f, &slot, 4);
    return f;
  }
  double d;
  std::memcpy(&d, &slot, 8);
  return d;
}
void slotwrite(uint64_t &slot, uint8_t type, double d) {
  slot = 0;
  if (type == 0x7f) { // JS ToInt32
    if (!std::isfinite(d) || d == 0)
      return;
    double v = std::fmod(std::trunc(d), 4294967296.0);
    if (v < 0)
      v += 4294967296.0;
    slot = uint32_t(v);
  } else if (type == 0x7d) {
    float f = float(d);
    std::memcpy(&slot, &f, 4);
  } else
    std::memcpy(&slot, &d, 8);
}
const void *validationImport(IM3Runtime, IM3ImportContext, uint64_t *, void *) {
  return "validation import must not run";
}
const void *importCall(IM3Runtime, IM3ImportContext ic, uint64_t *sp, void *) {
  auto &i = *static_cast<ImportData *>(ic->userdata);
  auto &s = *i.state;
  auto c = s.ctx;
  std::vector<JSValueRef> args;
  auto off = i.type.ret.size();
  for (size_t k = 0; k < i.type.args.size(); ++k)
    args.push_back(JSValueMakeNumber(c, slotread(sp[off + k], i.type.args[k])));
  JSValueRef ex = nullptr;
  if (!s.sync(true))
    return "WASM memory unavailable";
  auto result =
      JSObjectCallAsFunction(c, i.fn, nullptr, args.size(), args.data(), &ex);
  if (!ex && !i.type.ret.empty()) {
    double d = JSValueToNumber(c, result, &ex);
    if (!ex)
      slotwrite(sp[0], i.type.ret[0], d);
  }
  if (!s.sync(false))
    return "WASM memory unavailable";
  if (ex) {
    JSValueProtect(c, ex);
    s.pending = ex;
    return "JavaScript import threw";
  }
  return nullptr;
}
JSValueRef invoke(JSContextRef c, JSObjectRef function, JSObjectRef,
                  size_t argc, const JSValueRef argv[], JSValueRef *e) {
  auto *d = static_cast<ExportData *>(JSObjectGetPrivate(function));
  auto &s = *d->state;
  // Both pinned wasm3 builds save runtime->stack for nested m3_Call in
  // CallRawFunction. GL string imports call the module allocator this way.
  if (s.depth >= 8)
    return fail(c, e, "nested WASM call limit");
  auto n = m3_GetArgCount(d->fn), nr = m3_GetRetCount(d->fn);
  if (nr > 1)
    return fail(c, e, "multiple WASM results unsupported");
  if (nr && m3_GetRetType(d->fn, 0) != c_m3Type_i32 &&
      m3_GetRetType(d->fn, 0) != c_m3Type_f32 &&
      m3_GetRetType(d->fn, 0) != c_m3Type_f64)
    return fail(c, e, "unsupported WASM return type");
  std::vector<uint64_t> slots(n);
  std::vector<const void *> ptrs(n);
  for (uint32_t i = 0; i < n; i++) {
    auto t = m3_GetArgType(d->fn, i);
    uint8_t wt = t == c_m3Type_i32   ? 0x7f
                 : t == c_m3Type_f32 ? 0x7d
                 : t == c_m3Type_f64 ? 0x7c
                                     : 0;
    if (!wt)
      return fail(c, e, "unsupported WASM argument type");
    double x =
        JSValueToNumber(c, i < argc ? argv[i] : JSValueMakeUndefined(c), e);
    if (*e)
      return JSValueMakeUndefined(c);
    slotwrite(slots[i], wt, x);
    ptrs[i] = &slots[i];
  }
  if (!s.sync(false))
    return fail(c, e, "WASM memory unavailable");
  ++s.depth;
  auto err = m3_Call(d->fn, n, ptrs.data());
  --s.depth;
  if (s.pending) {
    *e = s.pending;
    JSValueUnprotect(c, s.pending);
    s.pending = nullptr;
    return JSValueMakeUndefined(c);
  }
  if (!s.sync(true))
    return fail(c, e, "WASM memory unavailable");
  if (err)
    return fail(c, e, std::string("WASM trap: ") + err);
  if (!nr)
    return JSValueMakeUndefined(c);
  auto t = m3_GetRetType(d->fn, 0);
  uint8_t wt = t == c_m3Type_i32   ? 0x7f
               : t == c_m3Type_f32 ? 0x7d
               : t == c_m3Type_f64 ? 0x7c
                                   : 0;
  if (!wt)
    return fail(c, e, "unsupported WASM return type");
  uint64_t out = 0;
  const void *p = &out;
  if (auto x = m3_GetResults(d->fn, 1, &p))
    return fail(c, e, x);
  return JSValueMakeNumber(c, slotread(out, wt));
}
JSClassRef callableClass() {
  static JSClassRef c = [] {
    JSClassDefinition d = kJSClassDefinitionEmpty;
    d.className = "Wasm3Function";
    d.finalize = finalize;
    d.callAsFunction = invoke;
    return JSClassCreate(&d);
  }();
  return c;
}
JSValueRef instantiate(JSContextRef c, JSObjectRef, JSObjectRef, size_t argc,
                       const JSValueRef argv[], JSValueRef *e) {
  try {
    if (argc < 1 || !JSValueIsObject(c, argv[0]))
      throw std::runtime_error("expected Uint8Array");
    auto input = JSValueToObject(c, argv[0], e);
    if (*e)
      return JSValueMakeUndefined(c);
    auto kind = JSValueGetTypedArrayType(c, input, e);
    if (*e)
      return JSValueMakeUndefined(c);
    if (kind != kJSTypedArrayTypeUint8Array)
      throw std::runtime_error("expected Uint8Array");
    auto len = JSObjectGetTypedArrayByteLength(c, input, e);
    if (*e)
      return JSValueMakeUndefined(c);
    auto offset = JSObjectGetTypedArrayByteOffset(c, input, e);
    if (*e)
      return JSValueMakeUndefined(c);
    auto buffer = JSObjectGetTypedArrayBuffer(c, input, e);
    if (*e)
      return JSValueMakeUndefined(c);
    auto ptr =
        static_cast<uint8_t *>(JSObjectGetArrayBufferBytesPtr(c, buffer, e));
    if (*e)
      return JSValueMakeUndefined(c);
    if (len > (64u << 20) || (len && !ptr))
      throw std::runtime_error("WASM module too large");
    auto s = std::make_shared<State>((JSGlobalContextRef)c);
    if (len)
      s->bytes.assign(ptr + offset, ptr + offset + len);
    auto meta = inspect(s->bytes);
    for (auto &x : meta.exports)
      if (x.kind != 0 && !(x.kind == 3 && x.name == "__data_end"))
        throw std::runtime_error("unsupported WASM export " + x.name +
                                 " (only functions supported)");
    s->env = m3_NewEnvironment();
    if (!s->env)
      throw std::runtime_error("wasm3 environment allocation failed");
    s->runtime = m3_NewRuntime(s->env, 256 * 1024, nullptr);
    if (!s->runtime)
      throw std::runtime_error("wasm3 runtime allocation failed");
    auto rootHolder = JSObjectMake(c, nullptr, nullptr);
    JSObjectSetPrototype(c, rootHolder, JSValueMakeNull(c));
    Root root(c, rootHolder);
    const bool validate = argc > 2 && JSValueToBoolean(c, argv[2]);
    if (meta.pages)
      s->createMemory(meta.pages);
    if (!validate && (meta.pages || meta.tableSize)) {
      if (argc < 2 || !JSValueIsObject(c, argv[1]))
        throw std::runtime_error("missing WASM env");
      auto env = getprop(c, JSValueToObject(c, argv[1], e), "env", e);
      if (*e || !JSValueIsObject(c, env))
        throw std::runtime_error("missing WASM env");
      auto object = JSValueToObject(c, env, e);
      if (meta.pages) {
        auto mem = getprop(c, object, "memory", e);
        if (*e || !JSValueIsObject(c, mem))
          throw std::runtime_error("missing WASM env.memory");
        auto buf = getprop(c, JSValueToObject(c, mem, e), "buffer", e);
        if (*e ||
            JSValueGetTypedArrayType(c, buf, e) != kJSTypedArrayTypeArrayBuffer)
          throw std::runtime_error("expected memory buffer");
        s->buffer = JSValueToObject(c, buf, e);
        String key("memory");
        JSObjectSetProperty(
            c, rootHolder, key.s, buf,
            kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly, e);
        if (*e || !s->sync(false))
          throw std::runtime_error("incompatible WASM env.memory");
      }
      if (meta.tableSize) {
        auto table = getprop(c, object, "table", e);
        if (*e || !JSValueIsObject(c, table))
          throw std::runtime_error("missing WASM env.table");
        auto n = getprop(c, JSValueToObject(c, table, e), "length", e);
        if (*e || !JSValueIsNumber(c, n) ||
            JSValueToNumber(c, n, e) != meta.tableSize)
          throw std::runtime_error("incompatible WASM table");
      }
    }
    if (auto err =
            m3_ParseModule(s->env, &s->module, s->bytes.data(), uint32_t(len)))
      throw std::runtime_error(std::string("WASM parse: ") + err);
    if (auto err = m3_LoadModule(s->runtime, s->module)) {
      m3_FreeModule(s->module);
      s->module = nullptr;
      throw std::runtime_error(std::string("WASM load: ") + err);
    }
    if (validate) {
      for (auto &imp : meta.imports) {
        if (imp.type >= meta.types.size())
          throw std::runtime_error("invalid import type");
        auto &t = meta.types[imp.type];
        std::string sig;
        sig += t.ret.empty() ? 'v' : sigtype(t.ret[0]);
        sig += '(';
        for (auto a : t.args)
          sig += sigtype(a);
        sig += ')';
        if (auto err = m3_LinkRawFunctionEx(s->module, imp.mod.c_str(),
                                            imp.name.c_str(), sig.c_str(),
                                            validationImport, nullptr))
          throw std::runtime_error(std::string("WASM validation link: ") + err);
      }
      if (auto err = m3_CompileModule(s->module))
        throw std::runtime_error(std::string("WASM compile: ") + err);
      return JSValueMakeUndefined(c);
    }
    JSObjectRef imports = nullptr;
    if (argc > 1 && JSValueIsObject(c, argv[1]))
      imports = JSValueToObject(c, argv[1], e);
    if (*e)
      return JSValueMakeUndefined(c);
    for (size_t i = 0; i < meta.imports.size(); ++i)
      for (size_t j = 0; j < i; ++j)
        if (meta.imports[i].mod == meta.imports[j].mod &&
            meta.imports[i].name == meta.imports[j].name)
          throw std::runtime_error(
              "duplicate WASM function import unsupported: " +
              meta.imports[i].mod + "." + meta.imports[i].name);

    for (auto &imp : meta.imports) {
      if (imp.type >= meta.types.size())
        throw std::runtime_error("invalid import type");
      auto &type = meta.types[imp.type];
      std::string sig;
      sig += type.ret.empty() ? 'v' : sigtype(type.ret[0]);
      sig += '(';
      for (auto t : type.args)
        sig += sigtype(t);
      sig += ')';
      auto ns = imports ? getprop(c, imports, imp.mod.c_str(), e) : nullptr;
      if (*e)
        return JSValueMakeUndefined(c);
      if (!ns || !JSValueIsObject(c, ns))
        throw std::runtime_error("missing WASM import " + imp.mod + "." +
                                 imp.name);
      auto obj = JSValueToObject(c, ns, e);
      auto v = getprop(c, obj, imp.name.c_str(), e);
      if (*e)
        return JSValueMakeUndefined(c);
      if (!JSValueIsObject(c, v))
        throw std::runtime_error("missing WASM function import " + imp.mod +
                                 "." + imp.name);
      auto fn = JSValueToObject(c, v, e);
      if (!JSObjectIsFunction(c, fn))
        throw std::runtime_error("WASM import is not callable: " + imp.mod +
                                 "." + imp.name);
      std::string rootName = std::to_string(s->imports.size());
      String rootKey(rootName.c_str());
      JSObjectSetProperty(
          c, rootHolder, rootKey.s, fn,
          kJSPropertyAttributeReadOnly | kJSPropertyAttributeDontDelete, e);
      if (*e)
        return JSValueMakeUndefined(c);
      auto data = std::make_unique<ImportData>();
      data->state = s.get();
      data->fn = fn;
      data->type = type;
      auto raw = data.get();
      s->imports.push_back(std::move(data));
      if (auto err =
              m3_LinkRawFunctionEx(s->module, imp.mod.c_str(), imp.name.c_str(),
                                   sig.c_str(), importCall, raw))
        throw std::runtime_error("WASM link " + imp.mod + "." + imp.name +
                                 ": " + err);
    }
    if (auto err = m3_RunStart(s->module)) {
      if (s->pending) {
        *e = s->pending;
        JSValueUnprotect(c, s->pending);
        s->pending = nullptr;
        return JSValueMakeUndefined(c);
      }
      throw std::runtime_error(std::string("WASM start: ") + err);
    }
    if (!s->sync(true))
      throw std::runtime_error("failed to initialize WASM memory");
    auto exports = JSObjectMake(c, nullptr, nullptr);
    JSObjectSetPrototype(c, exports, JSValueMakeNull(c));
    for (auto &x : meta.exports) {
      if (x.kind == 3) {
        auto global = m3_FindGlobal(s->module, x.name.c_str());
        M3TaggedValue value{};
        if (!global || m3_GetGlobal(global, &value) ||
            value.type != c_m3Type_i32)
          throw std::runtime_error("unsupported WASM global");
        auto obj = JSObjectMake(c, nullptr, nullptr);
        setprop(c, obj, "value", JSValueMakeNumber(c, value.value.i32), e);
        setprop(c, exports, x.name.c_str(), obj, e);
        continue;
      }
      IM3Function fn = nullptr;
      if (auto err = m3_FindFunction(&fn, s->runtime, x.name.c_str()))
        throw std::runtime_error("WASM export " + x.name + ": " + err);
      auto obj = JSObjectMake(c, callableClass(), new ExportData{s, fn});
      String rootKey("__nxrpg_wasm3_imports");
      JSObjectSetProperty(c, obj, rootKey.s, rootHolder,
                          kJSPropertyAttributeDontEnum |
                              kJSPropertyAttributeReadOnly |
                              kJSPropertyAttributeDontDelete,
                          e);
      if (*e)
        return JSValueMakeUndefined(c);
      setprop(c, exports, x.name.c_str(), obj, e);
      if (*e)
        return JSValueMakeUndefined(c);
    }
    return exports;
  } catch (const std::exception &x) {
    return fail(c, e, x.what());
  }
}
} // namespace

bool nxrpg_install_wasm3(JSGlobalContextRef c, JSValueRef *exception) {
  if (!c || !exception)
    return false;
  *exception = nullptr;
  String name("__nxrpg_wasm3_instantiate");
  auto fn = JSObjectMakeFunctionWithCallback(c, name.s, instantiate);
  JSObjectSetProperty(c, JSContextGetGlobalObject(c), name.s, fn,
                      kJSPropertyAttributeDontEnum, exception);
  if (*exception)
    return false;
  const char *source = R"JS((function(native){
 function bytes(x){if(x instanceof ArrayBuffer)return new Uint8Array(x); if(ArrayBuffer.isView(x))return new Uint8Array(x.buffer,x.byteOffset,x.byteLength); throw new TypeError('expected BufferSource');}
 function Module(x){if(!(this instanceof Module))throw new TypeError('Module requires new'); this._bytes=bytes(x).slice(); native(this._bytes,undefined,true);}
 function Instance(m,imports){if(!(this instanceof Instance))throw new TypeError('Instance requires new'); if(!(m instanceof Module))throw new TypeError('expected Module'); this.exports=native(m._bytes,imports);
   for(const key of Object.keys(this.exports)) {
     const f=this.exports[key];
     if(typeof f==='function') Object.setPrototypeOf(f, Function.prototype);
   }}
 function instantiate(x,imports){return Promise.resolve().then(function(){if(x instanceof Module)return new Instance(x,imports); var m=new Module(x); return {module:m,instance:new Instance(m,imports)};});}
 class Memory {
   constructor({initial,maximum=65536,shared=false}) {
     if(shared || !Number.isInteger(initial) || initial<1 || initial>1024 || maximum<initial)throw new RangeError('unsupported WASM memory limits');
     Object.defineProperty(this,'buffer',{value:new ArrayBuffer(initial*65536)});
   }
   grow(pages){if(pages!==0)throw new RangeError('fixed WASM memory');return this.buffer.byteLength/65536;}
 }
 class Table {
   constructor({element,initial,maximum=initial}) {
     if(element!=='anyfunc'||!Number.isInteger(initial)||initial<1||initial>65536||initial!==maximum)throw new RangeError('expected fixed WASM table');
     Object.defineProperty(this,'length',{value:initial});
   }
   get(){throw new Error('external WASM table access unsupported')}
   set(){throw new Error('external WASM table writes unsupported')}
 }
 async function responseBytes(response) {
   const r=await response;
   if(!r || r.ok===false || typeof r.arrayBuffer!=='function') throw new TypeError('Expected successful WASM response');
   return r.arrayBuffer();
 }
 globalThis.WebAssembly={Memory,Table,Module,Instance,instantiate,
   compile:async x=>new Module(x),
   compileStreaming:async r=>new Module(await responseBytes(r)),
   instantiateStreaming:async (r,imports)=>instantiate(await responseBytes(r),imports),
   validate(x){try{new Module(x);return true}catch{return false}}
 };
 })(__nxrpg_wasm3_instantiate))JS";
  String script(source);
  JSEvaluateScript(c, script.s, nullptr, nullptr, 1, exception);
  return !*exception;
}
