#ifdef NXRPG_JSC_WASM3
#include "jsc_wasm3.hpp"
#endif
#include "jsc_game_runtime.hpp"
#include "jsc_canvas_internal.hpp"
#include "jsc_game_session.hpp"
#include <chrono>

namespace nxrpg::jsc_mvz {
using namespace jsc;
namespace {
constexpr auto bridge = R"JS(
((g,io)=>{
  g.__nxJscRuntime=true;
  g.__nxMvCompress=s=>io('mvCompress',s);
  const launch='sdmc:/switch/nx.rpg/runtime/launch.json';
  g.__nx_utf8_encode=s=>new Uint8Array(io('encode',s));
  g.__nx_utf8_decode=b=>b.byteLength?io('decode',b):'';
  g.__nx_log=(level,line)=>io('log',String(line));
  const manifest=JSON.parse(g.__nx_utf8_decode(io('manifest')));
  if (manifest.game.engine==='rmmz') {
    if (manifest.coreOptions?.mvz?.pretendNwjs!==false) {
      g.__dirname=manifest.game.contentRoot;
      g.__filename=g.__dirname+'/index.html';
    }
    // JSC C API sessions have no browser event loop for deferred WASM compilation.
    // Keep the Promise contract and instantiate only through a real backend.
    const wasm=g.WebAssembly;
    if(wasm?.Module && wasm?.Instance){
      wasm.compile=async bytes=>new wasm.Module(bytes);
      wasm.instantiate=async (source,imports)=>{
        if(source instanceof wasm.Module)return new wasm.Instance(source,imports);
        const module=new wasm.Module(source);
        return {module,instance:new wasm.Instance(module,imports)};
      };
    } else io('log','[WARN] No browser WASM backend: Effekseer imports unavailable');
  }
  const logDir=manifest.logPath.slice(0,manifest.logPath.lastIndexOf('/'));
  const write=(p,b)=>b.byteLength===0?io('write',p):io('write',p,b);
  g.Switch={
    readFileSync:p=>p===launch?io('manifest'):io('read',p),
    async readFile(p){return p===launch?io('manifest'):io('readAsync',p)},
    statSync:p=>io('stat',p),
    readDirEntriesSync:p=>io('list',p.replace(/\/+$/,'')),
    readDirSync(p){return this.readDirEntriesSync(p)?.map(e=>e.name)??null},
    mkdirSync:p=>p===logDir?0:io('mkdir',p.replace(/\/+$/,'')),
    writeFileSync:write,nxrpgWriteSaveSync:write,nxrpgRecoverSaveSync:p=>io('recover',p),
    renameSync:(p,q)=>io('rename',p,q),removeSync:p=>io('remove',p),
    appendFileSync(p,data){if(p!==manifest.logPath)throw Error('Invalid log target');io('log',g.__nx_utf8_decode(data))},
    addGameFontFallback:(name,data)=>data.byteLength?io('font',data):false,
    nxrpgUtf8:g.__nx_utf8_decode,exit:()=>io('exit'),nxrpgForm:(initial,max)=>io('form',String(initial),max)
  };
  g.__nx_audio_decode_async=async b=>io('audioAsync',b);
  g.__nx_stream_playing=id=>io('streamStatus',id);
  g.__nx_audio_play=(...a)=>io('play',...a);
  g.__nx_audio_update=(...a)=>io('update',...a);
  g.__nx_audio_stop=id=>io('stop',id);
})(globalThis,__game_io);
)JS";
}
bool JscGameRuntime::accepts(const LaunchManifest &m) {
  const auto &g = m.game;
  const auto prefix = std::string(paths::kGamesDir) + "/";
  if (m.schema_version != 1 || g.core != CoreKind::JscMvz ||
      (g.engine != EngineKind::Rmmv && g.engine != EngineKind::Rmmz) ||
      !g.game_path.starts_with(prefix) || g.id.empty() || g.id == "." || g.id == ".." || g.id.size() > 128 ||
      g.id.find_first_not_of(
          "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") !=
          std::string::npos ||
      g.save_path != std::string(paths::kSavesDir) + "/" + g.id ||
      m.log_path != paths::game_log_path(g.id) ||
      m.return_to != paths::kLauncherNro)
    return false;
  const auto folder = g.game_path.substr(prefix.size());
  if (folder.empty() || folder == "." || folder == ".." ||
      folder.find_first_of("/\\:") != folder.npos ||
      folder.find('\0') != folder.npos)
    return false;
  if (g.content_root == g.game_path) return true;
  return g.content_root.size() == g.game_path.size() + 4 &&
         g.content_root.starts_with(g.game_path + "/") &&
         !strcasecmp(g.content_root.c_str() + g.game_path.size() + 1, "www");
}
struct JscGameRuntime::Impl {
  LaunchManifest manifest;
  WebRuntimeSubsystems sys;
  game::Session session;
  JSGlobalContextRef ctx = nullptr;
  Object tick = nullptr;
  std::unique_ptr<CanvasBindings> bindings;
  Impl(const LaunchManifest &m, WebRuntimeSubsystems services)
      : manifest(m), sys(services),
        session{paths::from_utf8(m.game.content_root),
                std::string(to_string(m.game.engine)), *sys.fonts, *sys.audio,
                *sys.window} {
    session.manifest = &manifest;
    session.saves = sys.saves;
    session.workers = sys.workers;
    session.logger = [this](const std::string &line) {
      std::ofstream log(sys.log_path, std::ios::app | std::ios::binary);
      log << line;
      if (line.empty() || line.back() != '\n')
        log << '\n';
    };
  }
  void fail(Value ex, std::string *error) {
    auto msg = ex ? JSValueToStringCopy(ctx, ex, nullptr) : nullptr;
    std::string line = "JSC execution failed";
    if (msg) {
      line = text(ctx, JSValueMakeString(ctx, msg));
      JSStringRelease(msg);
    }
    session.log("[nx.rpg][FATAL][core=jsc-mvz][code=JS_ERR] " + line);
    if (error)
      *error = line;
    session.failed = session.done = true;
  }
};
JscGameRuntime::JscGameRuntime(const LaunchManifest &m,
                               WebRuntimeSubsystems sys)
    : impl_(std::make_unique<Impl>(m, sys)) {}
JscGameRuntime::~JscGameRuntime() { shutdown(); }
bool JscGameRuntime::initialize(bool) {
  auto &i = *impl_;
  auto &s = i.sys;
  if (i.ctx || i.session.closing || !accepts(i.manifest) ||
      !s.workers->accepting() ||
      s.saves->save_root() != paths::from_utf8(i.manifest.game.save_path) ||
      s.log_path != paths::from_utf8(i.manifest.log_path))
    return false;
  i.session.log("[INFO] nx.rpg JSC LLInt runtime v1");
  i.ctx = JSGlobalContextCreate(nullptr);
  if (!i.ctx)
    return false;
  i.bindings = install_canvas(
      i.ctx, {*s.pixel_pool, *s.fonts, *s.image_decoder, *s.gfx, 96u << 20});
  if (!i.bindings)
    return false;
  JSClassDefinition def = kJSClassDefinitionEmpty;
  def.callAsFunction = game::Session::dispatch;
  auto cls = JSClassCreate(&def);
  auto fn = JSObjectMake(i.ctx, cls, &i.session);
  JSClassRelease(cls);
  set(i.ctx, JSContextGetGlobalObject(i.ctx), "__game_io", fn);
  Value ex = nullptr;
#ifdef NXRPG_JSC_WASM3
  if (!nxrpg_install_wasm3(i.ctx, &ex)) {
    i.fail(ex, nullptr);
    return false;
  }
#endif
  JSEvaluateScript(i.ctx, Key(bridge).s, nullptr, Key("game-bridge.js").s, 1,
                   &ex);
  if (ex) {
    i.fail(ex, nullptr);
    return false;
  }
  i.tick =
      object(i.ctx, get(i.ctx, JSContextGetGlobalObject(i.ctx), "__nx_tick"));
  JSValueProtect(i.ctx, i.tick);
  return true;
}
bool JscGameRuntime::run_script(std::string_view script, std::string_view url,
                                std::string *error) {
  auto &i = *impl_;
  if (!i.tick || i.session.done)
    return false;
  Value ex = nullptr;
  JSEvaluateScript(i.ctx, Key(std::string(script).c_str()).s, nullptr,
                   Key(std::string(url).c_str()).s, 1, &ex);
  if (ex)
    i.fail(ex, error);
  return !i.session.failed;
}
WebRuntimeFrameResult JscGameRuntime::tick_frame(const InputFrameState &p,
                                                 double) {
  auto &i = *impl_;
  WebRuntimeFrameResult out;
  i.sys.workers->pump_completions();
  i.bindings->pump();
  if (!i.session.done) {
    // Same absolute clock as __nx_now_ms, including during asynchronous boot.
    const auto now = std::chrono::duration<double, std::milli>(
                         std::chrono::steady_clock::now().time_since_epoch())
                         .count();
    auto num = [&](double x) { return JSValueMakeNumber(i.ctx, x); };
    Value args[] = {num(now),
                    num(p.buttons_held),
                    num(p.left_stick_x),
                    num(p.left_stick_y),
                    num(i.manifest.runtime.enable_touch ? p.touch_count : 0),
                    num(p.touch_x[0]),
                    num(p.touch_y[0]),
                    num(p.touch_x[1]),
                    num(p.touch_y[1])};
    Value ex = nullptr;
    JSObjectCallAsFunction(i.ctx, i.tick, nullptr, 9, args, &ex);
    if (ex)
      i.fail(ex, nullptr);
    out.drew_frame = i.bindings->flush();
  }
  out.exit_requested = i.session.done;
  return out;
}
bool JscGameRuntime::exit_requested() const { return impl_->session.done; }
bool JscGameRuntime::failed() const { return impl_->session.failed; }
void JscGameRuntime::shutdown() {
  auto &i = *impl_;
  if (!i.ctx)
    return;
  i.session.closing = true;
  i.sys.workers->stop_and_drain();
  i.session.log("[INFO] shutdown workers drained");
  if (i.tick)
    JSValueUnprotect(i.ctx, i.tick);
  i.tick = nullptr;
  i.bindings.reset();
  i.session.log("[INFO] shutdown canvas released");
  JSGlobalContextRelease(i.ctx);
  i.session.log("[INFO] shutdown context released");
  i.ctx = nullptr;
}
} // namespace nxrpg::jsc_mvz
