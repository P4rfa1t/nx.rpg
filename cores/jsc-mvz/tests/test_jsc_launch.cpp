#include "../src/jsc_game_runtime.hpp"
#include "nxrpg/paths.hpp"
#include "test_common.hpp"
#include <fstream>
#include <thread>
using namespace nxrpg;
using namespace nxrpg::jsc_mvz;
namespace fs = std::filesystem;

int main() {
  if (!GeneralHeap::initialize())
    return 1;
  test::TempDir tmp("jsc_launch");
  auto cwd = fs::current_path();
  fs::current_path(tmp.path());
  LaunchManifest m;
  m.session_id = "synthetic";
  m.game.id = "test";
  m.game.title = "test";
  m.game.core = CoreKind::JscMvz;
  m.game.engine = EngineKind::Rmmv;
  m.game.game_path = std::string(paths::kGamesDir) + "/test";
  m.game.content_root = m.game.game_path + "/www";
  m.game.save_path = std::string(paths::kSavesDir) + "/test";
  m.log_path = paths::game_log_path("test");
  m.return_to = paths::kLauncherNro;
  m.core_options.mvz.runtime = "jsc-mvz";
  NXRPG_CHECK(JscGameRuntime::accepts(m));
  auto content = m;
  content.game.content_root = m.game.game_path + "/WWW";
  NXRPG_CHECK(JscGameRuntime::accepts(content));
  content.game.content_root = m.game.game_path + "/www/other";
  NXRPG_CHECK(!JscGameRuntime::accepts(content));
  content.game.content_root = m.game.game_path + "/../www";
  NXRPG_CHECK(!JscGameRuntime::accepts(content));
  auto wrong = m;
  wrong.game.save_path += "/../other";
  NXRPG_CHECK(!JscGameRuntime::accepts(wrong));
  wrong = m;
  wrong.game.core = CoreKind::NxjsMvz;
  NXRPG_CHECK(!JscGameRuntime::accepts(wrong));
  test::write_bytes(fs::path(m.game.content_root) / "sample.bin", "test");
  fs::create_directories(fs::path(m.log_path).parent_path());
  fs::create_directories(fs::path(paths::kRuntimeDir));
  NXRPG_CHECK(m.save_to_file_atomic(fs::path(paths::kLaunchManifest)));
  auto loaded =
      LaunchManifest::load_from_file(fs::path(paths::kLaunchManifest));
  if (!loaded)
    return 2;
  {
    WorkerPool workers;
    NXRPG_CHECK(workers.start());
    IsolatedPixelPool pool(16 << 20);
    FontRegistry fonts;
    auto gfx = create_null_gfx_backend();
    auto decoder = create_wuffs_image_decoder();
    auto audio = create_miniaudio_engine();
    auto window = create_window_input();
    NXRPG_CHECK(gfx->initialize(1280, 720, false));
    RecoverableSaveStore saves(m.game.save_path);
    JscGameRuntime runtime(*loaded, {&pool, &workers, gfx.get(), decoder.get(),
                                     &fonts, audio.get(), window.get(), &saves,
                                     m.game.save_path, m.log_path});
    if (!runtime.initialize(false))
      return 3;
    std::string error;
#ifdef NXRPG_TEST_STREAM_BRIDGE
    NXRPG_CHECK(audio->initialize(48000, 2));
    NXRPG_CHECK_MSG(runtime.run_script(R"JS(
      const data = new ArrayBuffer(44 + 8000*2*15), v = new DataView(data);
      const u16=(i,x)=>v.setUint16(i,x,true), u32=(i,x)=>v.setUint32(i,x,true);
      const tag=(i,s)=>{for(let n=0;n<s.length;n++)v.setUint8(i+n,s.charCodeAt(n))};
      tag(0,'RIFF'); u32(4,data.byteLength-8); tag(8,'WAVEfmt ');u32(16,16);
      u16(20,1);u16(22,1);u32(24,8000);u32(28,16000);u16(32,2);u16(34,16);
      tag(36,'data');u32(40,data.byteLength-44);
      const ctx=new AudioContext(), src=ctx.createBufferSource();
      let streamError='', ended=0;
      ctx.decodeAudioData(data).then(clip=>{
        if (clip.duration!==15 || !clip.__bufId.stream || clip.__bufId.pcm) throw Error('bad stream');
        src.buffer=clip;src.loop=true;src.loopStart=.1;src.loopEnd=.3;src.onended=()=>ended++;
        src.start(0,.15);src.playbackRate.value=.9;
      }).catch(e=>{streamError=String(e)});
    )JS", "stream.js", &error), error);
    for(int n=0; n<300 && !audio->active_voice_count(); ++n) {
      runtime.tick_frame({}, 0);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    NXRPG_CHECK(audio->active_voice_count()==1);
    std::int16_t frames[512]{};
    for (int n=0; n<100; ++n) {
      audio->render_frames(frames,256);
      runtime.tick_frame({},0);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    NXRPG_CHECK_MSG(runtime.run_script(R"JS(
      if(streamError || ended || !__nx_stream_playing(src._voiceId)) throw Error(streamError || 'loop ended');
      src.stop();src.stop();if(ended!==1)throw Error('bad stop count');
    )JS", "stream-stop.js", &error), error);
    NXRPG_CHECK(audio->active_voice_count()==0);
#endif
    const bool ok = runtime.run_script(R"JS(
      const m=JSON.parse(__nx_utf8_decode(Switch.readFileSync('sdmc:/switch/nx.rpg/runtime/launch.json')));
      if (__nxMvCompress('保存🍵かな') !== 'rvyg1tQ8G4rvuNIMhWDEAA==' ||
          __nxMvCompress('') !== 'QAA=' || __nxMvCompress('hello') !== 'BYUwNmD2QAA=')
        throw Error('MV encoding mismatch');
      const save=m.game.savePath+'/file1.rpgsave', asset=m.game.contentRoot+'/sample.bin';
      Switch.mkdirSync(m.game.savePath);
      for (const p of [asset,m.game.savePath+'/../other/x',m.game.savePath+'/.nxrpg-save-txn/tmp']) {
        let denied=false; try {Switch.writeFileSync(p,__nx_utf8_encode('bad'))} catch {denied=true}
        if (!denied) throw Error('unconfined write');
      }
      Switch.nxrpgWriteSaveSync(save,new Uint8Array(0));
      if(Switch.readFileSync(save).byteLength!==0)throw Error('empty file');
      Switch.nxrpgWriteSaveSync(save,__nx_utf8_encode('old'));
      Switch.renameSync(save,save+'.bak');
      Switch.nxrpgWriteSaveSync(save,__nx_utf8_encode('new'));
      if(__nx_utf8_decode(Switch.readFileSync(save+'.bak'))!=='old')throw Error('rename');
      Switch.removeSync(save+'.bak');
      Promise.all([Switch.readFile(asset),__nx_audio_decode_async(new Uint8Array([1,2])).then(()=>false,()=>true)])
        .then(([b,rejected])=>{if(__nx_utf8_decode(b)==='test'&&rejected)Switch.exit()});
    )JS",
                                       "synthetic.js", &error);
    NXRPG_CHECK_MSG(ok, error);
    for (int n = 0; n < 500 && !runtime.exit_requested(); ++n) {
      runtime.tick_frame({}, 0);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    NXRPG_CHECK(runtime.exit_requested() && !runtime.failed());
    runtime.shutdown();
    NXRPG_CHECK(saves.read_save("file1.rpgsave") == "new");
    NXRPG_CHECK(!fs::exists(m.game.save_path + "/file1.rpgsave.bak"));
    WorkerPool restartWorkers;
    NXRPG_CHECK(restartWorkers.start());
    JscGameRuntime restart(*loaded, {&pool, &restartWorkers, gfx.get(), decoder.get(),
                                     &fonts, audio.get(), window.get(), &saves,
                                     m.game.save_path, m.log_path});
    NXRPG_CHECK(restart.initialize(false));
    NXRPG_CHECK_MSG(restart.run_script(R"JS(
      const m=JSON.parse(__nx_utf8_decode(Switch.readFileSync('sdmc:/switch/nx.rpg/runtime/launch.json')));
      if (__nx_utf8_decode(Switch.readFileSync(m.game.savePath+'/file1.rpgsave'))!=='new')
        throw Error('save did not persist');
      Switch.readFile(m.game.contentRoot+'/sample.bin');
      Switch.exit();
    )JS", "restart.js", &error), error);
    restart.shutdown();
    // A new MZ session must initialize its own paths and WASM Promise wrappers.
    loaded->game.engine = EngineKind::Rmmz;
    WorkerPool mz_workers;
    NXRPG_CHECK(mz_workers.start());
    JscGameRuntime mz(*loaded, {&pool, &mz_workers, gfx.get(), decoder.get(),
                                &fonts, audio.get(), window.get(), &saves,
                                m.game.save_path, m.log_path});
    if (!mz.initialize(false))
      return 4;
    NXRPG_CHECK_MSG(mz.run_script(R"JS(
      if (__dirname!=='sdmc:/switch/nx.rpg/games/test/www'||__filename!==__dirname+'/index.html')
        throw Error('wrong NW.js root');
      const bytes=new Uint8Array([0,97,115,109,1,0,0,0]);
      (async()=>{
        const W=WebAssembly, pair=await W.instantiate(bytes);
        if (!(pair.module instanceof W.Module && pair.instance instanceof W.Instance)) return;
        if (!(await W.instantiate(await W.compile(bytes)) instanceof W.Instance)) return;
        try {await W.instantiate(bytes.subarray(0,3))} catch {Switch.exit()}
      })();
    )JS", "synthetic-mz.js", &error), error);
    for (int n = 0; n < 10 && !mz.exit_requested(); ++n)
      mz.tick_frame({}, 0);
    NXRPG_CHECK(mz.exit_requested() && !mz.failed());
    mz.shutdown();
    audio->shutdown();
    gfx->shutdown();
  }
  fs::current_path(cwd);
  GeneralHeap::finalize();
  return test::finish();
}
