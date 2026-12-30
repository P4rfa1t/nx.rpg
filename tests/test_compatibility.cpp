#include "launcher/services/compatibility.hpp"
#include "nxrpg/paths.hpp"
#include "rgss_fixture.hpp"
#include <algorithm>
using namespace nxrpg;
using namespace nxrpg::launcher;
using test::write_bytes;
using C = Compatibility;

int main() {
  test::TempDir card("seven_engines");
  for (auto engine : {EngineKind::Rm2k, EngineKind::Rm2k3, EngineKind::Rmxp, EngineKind::Rmvx,
                      EngineKind::Rmvxa, EngineKind::Rmmv, EngineKind::Rmmz}) {
    LaunchManifest m;
    m.game.id = std::string(to_string(engine));
    m.game.engine = engine;
    m.game.core = core_for_engine(engine);
    m.runtime.rgss_version = rgss_version_for_engine(engine);
    auto root = card.path() / "games" / m.game.id;
    m.game.content_root = m.game.game_path = paths::utf8(root);
    auto check = [&](C expected, bool rtp = false) {
      auto r = inspect_game(m, rtp);
      NXRPG_CHECK_MSG(r.status == expected, m.game.id);
      NXRPG_CHECK(r.checked && !r.findings.empty());
      return r;
    };
    auto has = [](const CompatibilityReport& r, std::string_view key) {
      return std::ranges::any_of(r.findings, [=](const Finding& item){ return item.reason == key; });
    };
    if (m.game.core == CoreKind::EasyRpg) {
      write_bytes(root / "RPG_RT.ldb", "db");
      check(C::Blocked);
      write_bytes(root / "RPG_RT.lmt", "map");
      check(C::Clear);
      check(C::Limited, true);
      write_bytes(root / "DynRPG.ini", "config");
      check(C::Limited);
      write_bytes(root / "DynPlugins/Audio.dll", "test");
      write_bytes(root / "DynPatches/test.ips", "test");
      auto legacy = check(C::Limited);
      NXRPG_CHECK(has(legacy,"dyn") && has(legacy,"runtime") && has(legacy,"patch"));
      write_bytes(root / "ultimate_rt_eb.dll", "fixture");
      NXRPG_CHECK(check(C::Limited).findings.size() == legacy.findings.size()+1);
      write_bytes(root / "Custom.exe", "fixture");
      check(C::Unknown);
    } else if (m.game.core == CoreKind::MkxpZ) {
      auto file = root / "Data" / (m.runtime.rgss_version == 3 ? "Scripts.rvdata2" : m.runtime.rgss_version == 2 ? "Scripts.rvdata" : "Scripts.rxdata");
      write_bytes(file, pack("Win32API.new('user32','FindWindow')"));
      check(C::Clear);
      check(C::Limited, true);
      write_bytes(file, pack("Win32API.new('external','Play')"));
      check(C::Limited);
      write_bytes(root / "external.dll", "fixture");
      NXRPG_CHECK(has(check(C::Limited), "windows"));
      write_bytes(file, pack("require 'fixture.so'\nFont.default_name = 'Fallback'"));
      auto ruby = check(C::Unknown);
      NXRPG_CHECK(has(ruby,"native") && has(ruby,"font"));
      std::filesystem::remove(file);
      write_bytes(root / (m.runtime.rgss_version == 3 ? "Game.rgss3a" : m.runtime.rgss_version == 2 ? "Game.rgss2a" : "Game.rgssad"), "fixture");
      NXRPG_CHECK(has(check(C::Unknown), "opaque"));
      write_bytes(file, pack("Win32API.new('rpcrt4', 'UuidFromStringA')"));
      check(C::Clear);
      write_bytes(file, pack("Win32API.new('kernel32', 'RtlMoveMemory')"));
      NXRPG_CHECK(has(check(C::Limited), "buffer"));
      write_bytes(file, pack("Win32API.new(variable,'Init')"));
      check(C::Unknown);
    } else {
      write_bytes(root / "index.html", "start");
      write_bytes(root / "js/plugins.js", R"(var $plugins=[{"name":"skip","status":false}];)");
      check(C::Clear);
      write_bytes(root / "js/plugins.js", R"(var $plugins=[{"name":"Tools","status":true}];)");
      check(C::Blocked);
      write_bytes(root / "js/plugins.js", R"(var $plugins=[{"name":"Tools","status":true}].filter(enabled);)");
      check(C::Unknown);
      write_bytes(root / "js/plugins.js", "// generated\nvar $plugins =\n[{\"name\":\"Tools\",\"status\":true}];\n");
      check(C::Blocked);
      write_bytes(root / "js/plugins.js", R"([{"name":"■■■Tools■■■ ","status":true,"description":"","parameters":{}}])");
      NXRPG_CHECK(has(check(C::Unknown),"heading"));
      write_bytes(root / "js/plugins.js", R"([{"name":"■■■Tools■■■","status":true,"description":"","parameters":{"on":true}}])");
      check(C::Blocked);
      write_bytes(root / "js/plugins.js", R"([{"name":"Tools","status":true}])");
      write_bytes(root / "js/plugins/Tools.js", "/* require('socket') */ document.createElement('canvas'); navigator.userAgent; // MediaRecorder");
      check(C::Clear);
      write_bytes(root / "js/plugins/Tools.js", "require('pixi.js')");
      NXRPG_CHECK(has(check(C::Unknown),"pixi"));
      write_bytes(root / "js/plugins/Tools.js", "require('child_process');require('child_process')");
      auto repeated = check(C::Limited);
      NXRPG_CHECK(std::ranges::count_if(repeated.findings, [](auto& f){return f.reason == "external_process";}) == 1);
      check(C::Limited);
      write_bytes(root / "audio/bgm/intro.ogg", "test");
      write_bytes(root / "movies/intro.webm", "test");
      write_bytes(root / "js/plugins/Tools.js", "require('bridge.node'); require('nw.gui'); document.createElement('canvas'); WebGLRenderingContext");
      auto web = check(C::Unknown);
      NXRPG_CHECK(has(web,"native") && has(web,"api") && has(web,"media") && has(web,"wrapped"));
      write_bytes(root / "js/plugins/Tools.js", "require(name)");
      check(C::Unknown);
    }
  }
  LaunchManifest cached;
  cached.game.id = "test-mv";
  cached.game.engine = EngineKind::Rmmv;
  cached.game.core = CoreKind::NxjsMvz;
  auto game = card.path() / "games/test-mv";
  cached.game.content_root = paths::utf8(game);
  auto core = card.path() / "cores/nxjs-mvz.nro";
  write_bytes(core, "core1");
  write_bytes(game / "index.html", "start");
  write_bytes(game / "js/plugins.js", "[]");
  auto run = [&](bool force = false) { return check_compatibility(cached, false, card.path(), force); };
  NXRPG_CHECK(!run().cached && run().cached);
  NXRPG_CHECK(!run(true).cached && run().cached);
  std::string nro(0x6000, '\0');
  nro.replace(16, 4, "NRO0");
  nro[25] = 0x10;
  nro.replace(0x1000, 4, "ASET");
  nro[0x1019] = 1;
  nro[0x1021] = 0x40;
  write_bytes(core, nro);
  auto timestamp = std::filesystem::last_write_time(core);
  NXRPG_CHECK(!run().cached && run().cached);
  nro[0x4160] = '2';
  write_bytes(core, nro);
  std::filesystem::last_write_time(core, timestamp);
  NXRPG_CHECK(!run().cached && run().cached);
  write_bytes(game / "js/plugins.js", R"([{"name":"Extra","status":true}])");
  auto missing = run();
  NXRPG_CHECK(!missing.cached && missing.status == C::Blocked && run().cached);
  write_bytes(game / "js/plugins/Extra.js", "require('path')");
  NXRPG_CHECK(!run().cached && run().status == C::Clear);
  auto cache = card.path() / "cache/compatibility/test-mv.json";
  std::ifstream input(cache);
  std::string text((std::istreambuf_iterator<char>(input)), {});
  input.close();
  auto rules = text.find("\"rules\":3");
  NXRPG_CHECK(rules != text.npos);
  if (rules != text.npos) text[rules+8] = '0';
  write_bytes(cache, text);
  NXRPG_CHECK(!run().cached && run().cached);
  write_bytes(cache, "{");
  NXRPG_CHECK(!run().cached && run().cached);
  write_bytes(game / "js/plugins/Extra.js", "require('socket')");
  auto changed = run();
  NXRPG_CHECK(!changed.cached && changed.status == C::Limited);
  cached.core_options.mvz.pretend_nwjs = false;
  NXRPG_CHECK(!run().cached && run().cached);
  auto log = card.path() / "logs/games/test-mv.log";
  write_bytes(log, "[INFO] nxjs-mvz session start game=test-mv engine=rmmv\n[INFO] MV started Scene_Map\n");
  auto history = run();
  NXRPG_CHECK(history.cached && std::ranges::any_of(history.findings, [](auto& f){return f.reason == "reached";}));
  for (const auto& first : {std::string("jsc-mvz"), std::string("nxjs-mvz")}) {
    const auto second = first == "jsc-mvz" ? "nxjs-mvz" : "jsc-mvz";
    write_bytes(log, "[INFO] " + first + " session start game=test-mv engine=rmmv\n[INFO] MV started Scene_Map\n"
                     "[INFO] " + second + " session start game=test-mv engine=rmmv\n");
    NXRPG_CHECK(std::ranges::none_of(run().findings, [](auto& f){return f.reason == "reached";}));
  }
  cached.game.engine = EngineKind::Rmmz;
  write_bytes(log, "[INFO] nxjs-mvz session start game=test-mv engine=rmmz\n[INFO] MZ started Scene_Title\n");
  auto mz = run();
  NXRPG_CHECK(mz.findings.front().reason == "reached" && mz.findings.front().evidence == "Scene_Title");
  cached.game.engine = EngineKind::Rmvxa;
  cached.game.core = CoreKind::MkxpZ;
  cached.runtime.rgss_version = 3;
  write_bytes(game / "Data/Scripts.rvdata2", pack("Win32API.new('fixture','Play')"));
  write_bytes(game / "fixture.dll", "mock");
  NXRPG_CHECK(run().status == C::Limited);
  write_bytes(log, "---- mkxp-z session start (game=test-mv) ----\n[Win32API] unsupported extra:Draw at script=4 line=9 source=runtime\n");
  auto observed = run();
  NXRPG_CHECK(std::ranges::any_of(observed.findings, [](auto& f){return f.reason == "observed" && f.evidence == "extra.dll:Draw";}));
  write_bytes(log, "---- mkxp-z session start (game=test-mv) ----\n[RGSS] exception LoadError\n[RGSS] message fixture:Play needs a Switch-compatible library\n[RGSS] frame=1 001:Test:1:in `init'\nShutting down.\n");
  auto known = run();
  NXRPG_CHECK(known.cached && known.status == C::Blocked);
  write_bytes(log, "---- mkxp-z session start (game=test-mv) ----\n");
  NXRPG_CHECK(run().status == C::Limited);
  write_bytes(log, "---- mkxp-z session start (game=test-mv) ----\n[Win32API] declared user32:FindWindow at script=9 source=runtime\n[Win32API] declared other:Init at script=1 source=runtime\n");
  auto declarations = run();
  NXRPG_CHECK(declarations.cached && declarations.status == C::Unknown);
  NXRPG_CHECK(std::ranges::any_of(declarations.findings, [](auto& f){return f.reason == "wrapped" && f.evidence == "user32.dll:FindWindow";}));
  NXRPG_CHECK(std::ranges::any_of(declarations.findings, [](auto& f){return f.reason == "declared" && f.evidence == "other.dll:Init";}));
  return test::finish();
}
