#include <atomic>
#include <chrono>
#include <thread>

#include "jsc_mvz/jsc_canvas.hpp"
#include "test_common.hpp"
using namespace nxrpg::jsc_mvz;

namespace {
struct ThreadCheckedDecoder final : IImageDecoder {
  const std::thread::id owner = std::this_thread::get_id();
  std::atomic<bool> wrong_thread{false}, fail_once{true};
  std::atomic<unsigned> attempts{0};
  std::unique_ptr<IImageDecoder> decoder = create_wuffs_image_decoder();
  ImageFormat sniff(std::span<const uint8_t> input) const noexcept override {
    return decoder->sniff(input);
  }
  bool decode_into_pool(std::span<const uint8_t> input, IsolatedPixelPool& pool,
                        DecodedImage& out) override {
    if (owner == std::this_thread::get_id()) wrong_thread = true;
    ++attempts;
    if (input.size() > 1 && fail_once.exchange(false)) {
      // Simulate transient pressure without allocating an oversized buffer.
      (void)pool.allocate(pool.stats().capacity_bytes + 1);
      return false;
    }
    return decoder->decode_into_pool(input, pool, out);
  }
  ImageDecoderStats stats() const noexcept override { return decoder->stats(); }
};
void run() {
  IsolatedPixelPool pool(16 * 1024 * 1024);
  FontRegistry fonts;
  auto font = std::getenv("NXRPG_TEST_CJK_FONT");
  if (!font || !fonts.load_font_file(font)) {
    NXRPG_CHECK_MSG(false, "Set NXRPG_TEST_CJK_FONT to a local CJK font");
    return;
  }
  // Exercise the first face after registering another font.
  NXRPG_CHECK(fonts.load_font_file(font));
  ThreadCheckedDecoder decoder;
  auto gfx = create_null_gfx_backend();
  NXRPG_CHECK(gfx->initialize(1280, 720, false));
  auto js = create_jsc_canvas_engine({pool, fonts, decoder, *gfx});
  if (!js || !js->initialize({.kind = JsEngineKind::Jsc})) {
    NXRPG_CHECK_MSG(false, "Canvas initialization failed");
    return;
  }
  auto eval = [&](std::string_view src) {
    return js->eval_script(src, "canvas-test.js");
  };
  auto check = [&](std::string_view src) {
    auto result = eval(src);
    NXRPG_CHECK_MSG(
        result.ok && result.value_utf8 == "true",
        std::string(src) + "\n" + result.exception_utf8 + result.value_utf8);
  };
  check(R"JS(
    const a=new OffscreenCanvas(128,80), c=a.getContext('2d');
    const pixel=(x,y)=>c.getImageData(x,y,1,1).data.join(',');
    c.fillStyle='#ff0000'; c.fillRect(0,0,4,4);
    c.save(); c.translate(8,8); c.scale(2,2); c.fillStyle='#00ff00'; c.fillRect(0,0,3,3); c.restore();
    c.fillRect(20,20,2,2);
    pixel(0,0)==='255,0,0,255' && pixel(12,12)==='0,255,0,255' && pixel(20,20)==='255,0,0,255'
  )JS");
  check(
      R"JS(c.save(); c.beginPath();c.rect(30,0,4,4);c.clip();c.fillRect(28,0,12,10);c.restore();
    c.beginPath(); c.moveTo(40,0); c.lineTo(50,0); c.lineTo(50,10); c.closePath(); c.fill();
    pixel(31,1)==='255,0,0,255' && pixel(35,1)==='0,0,0,0' && pixel(48,2)==='255,0,0,255')JS");
  check(
      R"JS(c.save(); c.setTransform(1,0,0,1,60,8); c.rotate(Math.PI/2); c.fillRect(0,0,6,6); c.restore();
    const grad=c.createLinearGradient(70,0,90,0);grad.addColorStop(0,'#ff0000');grad.addColorStop(1,'#0000ff');
    c.fillStyle=grad;c.fillRect(70,0,20,5); pixel(56,10)==='255,0,0,255' && c.getImageData(71,1,1,1).data[0]>200)JS");
  check(R"JS((()=>{
    for(const n of [3,5]) {
      const g=c.createRadialGradient(100,40,0,100,40,12);
      g.addColorStop(1,'#0000ff');g.addColorStop(0,'#ff0000');
      g.addColorStop(.5,'#00ff00');
      if(n===5){g.addColorStop(.25,'#ff0000');g.addColorStop(.75,'#0000ff')}
      c.fillStyle=g;c.fillRect(88,28,24,24);
      if(c.getImageData(100,40,1,1).data[0]<200 || c.getImageData(111,40,1,1).data[2]<200)return false;
    }
    return true;
  })())JS");
  check(
      R"JS(const view=new Uint8ClampedArray([9,9,9,9,0,0,255,255,9]).subarray(4,8);
    c.putImageData({width:1,height:1,data:view},5,5);
    const cut=c.getImageData(-1,-1,2,2);
    cut.data instanceof Uint8ClampedArray && cut.data[3]===0 && cut.data[12]===255 &&
    pixel(5,5)==='0,0,255,255' && c.getImageData(6,6,-1,-1).data[2]===255 && pixel(2147483647,0)==='0,0,0,0')JS");
  for (auto bad :
       {"c.getImageData(0,0,0,1)", "c.getImageData(0,0,2147483647,2)",
        "a.width=99999999", "c.putImageData({width:2,height:2,data:view},0,0)",
        "c.createImageData(0,1)"})
    NXRPG_CHECK(!eval(bad).ok);
  check(
      "a.width===128 && pixel(5,5)==='0,0,255,255' && a.syncTexture() && "
      "a.syncTexture()");
  NXRPG_CHECK(gfx->stats().uploads == 1);
  check("c.clearRect(5,5,1,1);a.syncTexture() && pixel(5,5)==='0,0,0,0'");
  NXRPG_CHECK(gfx->stats().dirty_sub_uploads == 1);
  check(R"JS(c.font='24px sans-serif';c.fillStyle='#ffffff';
    function glyph(s){c.clearRect(0,0,128,80);c.fillText(s,2,40);const b=c.getImageData(0,0,128,80).data;
      if(c.measureText(s).width<=0||!b.some(x=>x))throw Error('empty glyph');return b.join(',')}
    glyph('中')!==glyph('文') && glyph('あ')!==glyph('テ'))JS");
  check(R"JS(const src=new OffscreenCanvas(2,1),s=src.getContext('2d');
    s.fillStyle='#ff0000';s.fillRect(0,0,1,1);s.fillStyle='#0000ff';s.fillRect(1,0,1,1);
    c.clearRect(0,0,128,80); c.imageSmoothingEnabled=false; c.drawImage(src,0,0);c.drawImage(src,0,2,8,4);c.drawImage(src,1,0,1,1,10,2,6,4);
    pixel(0,0)==='255,0,0,255' && pixel(7,4)==='0,0,255,255' && pixel(10,2)==='0,0,255,255')JS");
  bool called = false;
  NXRPG_CHECK(js->register_host_function("done", [&](std::string_view) {
    NXRPG_CHECK(std::this_thread::get_id() == decoder.owner);
    called = true;
    return JsEvalResult{true, "ok", {}};
  }));
  check(
      R"JS(const png=Uint8Array.from(atob(src.toDataURL().split(',')[1]),v=>v.charCodeAt(0));
    let ok=false,failed=false; Image.nxrpgDecode(png.buffer).then(img=>{
      c.drawImage(img,1,0,1,1,16,2,8,8);ok=pixel(18,4)==='0,0,255,255';img.close();__nxrpg_call('done');});
    Image.nxrpgDecode(new Uint8Array([0]).buffer).catch(()=>failed=true); true)JS");
  std::thread other([&] { js->drain_microtasks(); });
  other.join();
  NXRPG_CHECK(!called);
  for (int i = 0; i < 500 && eval("ok&&failed").value_utf8 != "true"; ++i) {
    js->drain_microtasks();
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  check("ok&&failed");
  NXRPG_CHECK(called && !decoder.wrong_thread &&
              decoder.stats().decoded_png == 1 && decoder.attempts == 3);
  const auto failures = pool.stats().failed_allocations;
  NXRPG_CHECK(!eval("a.width=16384; a.height=1024").ok);
  NXRPG_CHECK(pool.stats().failed_allocations == failures + 2);
  check("a.width===16384 && a.height===80");
  check(
      "a.width=32; a.width===32 && pixel(0,0)==='0,0,0,0' && "
      "c.fillStyle==='#000000'");
  check("a.height=28; a.width===32 && a.height===28 && c.canvas===a");
  const auto beforeReset = pool.stats().total_allocations;
  check("c.save();c.translate(5,5);c.fillRect(0,0,8,8);a.width=a.width;"
        "c.fillStyle='red';c.fillRect(0,0,1,1);pixel(0,0)==='255,0,0,255'&&pixel(5,5)==='0,0,0,0'");
  NXRPG_CHECK(pool.stats().total_allocations == beforeReset);
  check("a.close();a.close();src.close();true");
  NXRPG_CHECK(!eval("c.fillRect(0,0,1,1)").ok);
  check(
      "for(let i=0;i<512;i++){const t=new "
      "OffscreenCanvas(64,64);t.syncTexture();t.close()} true");
  NXRPG_CHECK(pool.stats().live_allocations == 0 &&
              gfx->stats().active_textures == 0);
  // Leave the engine alive and drop references without explicit close().
  // Use the host-only synchronous test hook, never on a Switch frame.
  check(R"JS((()=>{const batch=Array.from({length:128},()=>new OffscreenCanvas(32,32));
    for(const temp of batch) temp.syncTexture(); return true})())JS");
  NXRPG_CHECK(gfx->stats().active_textures == 128);
  js->collect_for_test();
  NXRPG_CHECK(gfx->stats().active_textures == 0);
  NXRPG_CHECK(pool.stats().live_allocations == 0);
  // A menu plugin may retain an old context across refreshes. Only a dead
  // handle is recyclable and the fresh surface must expose transparent pixels.
  check(R"JS(globalThis.__nxCanvasSource='MenuCommand';
    const held=new OffscreenCanvas(344,614), pen=held.getContext('2d');
    pen.fillStyle='red';pen.fillRect(0,0,2,2);
    (()=>{const t=new OffscreenCanvas(344,614);t.getContext('2d').fillRect(0,0,2,2);t.syncTexture()})();true)JS");
  js->collect_for_test();
  const auto beforeReuse = pool.stats().total_allocations;
  check(R"JS(const fresh=new OffscreenCanvas(344,614);
    fresh.getContext('2d').getImageData(0,0,1,1).data[3]===0 &&
    pen.getImageData(0,0,1,1).data[0]===255)JS");
  NXRPG_CHECK(pool.stats().total_allocations == beforeReuse);
  NXRPG_CHECK(gfx->stats().active_textures == 0);
  check("held.close();fresh.close();true");
  const auto startMenu = pool.stats().total_allocations;
  for (int n=0; n<30; ++n) {
    check("(()=>{for(let i=0;i<4;i++)new OffscreenCanvas(344,614);return true})()");
    js->collect_for_test();
    NXRPG_CHECK(pool.stats().live_allocations <= 4);
  }
  NXRPG_CHECK(pool.stats().total_allocations - startMenu < 120);
  check("delete globalThis.__nxCanvasSource;true");
  for (int n=0; n<3; ++n) js->drain_microtasks();
  NXRPG_CHECK(pool.stats().live_allocations == 0);
  check("screen.getContext('2d').fillRect(0,0,30,10);true");
  NXRPG_CHECK(js->flush_screen());
  NXRPG_CHECK(!js->flush_screen());
  check("for(let i=0;i<64;i++)Image.nxrpgDecode(png.buffer);true");
  js->shutdown();
  NXRPG_CHECK(pool.stats().live_allocations == 0 &&
              gfx->stats().active_textures == 0);
  NXRPG_CHECK(js->initialize({.kind = JsEngineKind::Jsc}));
  check("typeof a==='undefined'");
  js->shutdown();
  auto limited = create_jsc_canvas_engine({pool, fonts, decoder, *gfx, 4 << 20});
  NXRPG_CHECK(limited->initialize({.kind = JsEngineKind::Jsc}));
  const auto pressure = limited->eval_script(R"JS(
    const menu=new OffscreenCanvas(1920,1920), slot=new OffscreenCanvas(900,900);
    let rejected=false;
    try { new OffscreenCanvas(900,900); } catch(e) {
      rejected=/900x900 source=Canvas canvasLive=2 .*emergencyGC=1 mainFree=\d+\/\d+\/\d+ reserveFree=\d+\/\d+\/\d+ canvasTop=/.test(e.message);
    }
    const pen=slot.getContext('2d'); pen.fillStyle='red'; pen.fillRect(1,1,1,1);
    const red=pen.getImageData(1,1,1,1).data[0];
    slot.close(); const again=new OffscreenCanvas(900,900); again.close(); menu.close();
    rejected && red===255
  )JS", "scene-pressure.js");
  NXRPG_CHECK_MSG(pressure.ok && pressure.value_utf8 == "true", pressure.exception_utf8);
  limited->shutdown();
  NXRPG_CHECK(pool.stats().live_allocations == 0);
  gfx->shutdown();
}
}  // namespace
int main() {
  if (!GeneralHeap::initialize()) return 1;
  run();
  GeneralHeap::finalize();
  return nxrpg::test::finish();
}
