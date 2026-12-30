#include "../src/jsc_wasm3.hpp"
#include <JavaScriptCore/JavaScript.h>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <vector>

static void run(JSGlobalContextRef c, const char *source) {
  JSStringRef script = JSStringCreateWithUTF8CString(source);
  JSValueRef ex = nullptr;
  JSValueRef value = JSEvaluateScript(c, script, nullptr, nullptr, 1, &ex);
  JSStringRelease(script);
  if (ex || !JSValueToBoolean(c, value)) {
    JSStringRef text = JSValueToStringCopy(c, ex ? ex : value, nullptr);
    char buf[2048] = {};
    JSStringGetUTF8CString(text, buf, sizeof(buf));
    JSStringRelease(text);
    std::fprintf(stderr, "FAIL: %s\n", buf);
    std::exit(1);
  }
}
int main(int argc, char **argv) {
  auto c = JSGlobalContextCreate(nullptr);
  JSValueRef ex = nullptr;
  if (!nxrpg_install_wasm3(c, &ex))
    return 1;
  run(c, R"JS((function(){
 const b=new Uint8Array([0,97,115,109,1,0,0,0,1,6,1,96,1,127,1,127,2,11,1,3,101,110,118,3,105,110,99,0,0,3,2,1,0,7,7,1,3,114,117,110,0,1,10,8,1,6,0,32,0,16,0,11]);
 let mod=new WebAssembly.Module(b), calls=0;
 let inst=new WebAssembly.Instance(mod,{env:{inc(x){calls++;return x+4;}}});
 let f=inst.exports.run; if(f(38)!==42 || calls!==1)return false;
 let threw=false; try{new WebAssembly.Instance(mod,{env:{}})}catch(e){threw=String(e).includes('env.inc')} if(!threw)return false;
 let boom=false; try{new WebAssembly.Instance(mod,{env:{inc(){throw new Error('import boom')}}}).exports.run(1)}catch(e){boom=String(e).includes('import boom')} if(!boom)return false;
 let floating=b.slice(); floating[13]=124; floating[15]=124; let fi=new WebAssembly.Instance(new WebAssembly.Module(floating),{env:{inc(x){return x+0.5}}}); if(fi.exports.run(2.25)!==2.75)return false;
 let padded=new Uint8Array(b.length+7); padded.set(b,3); let sliced=new WebAssembly.Module(padded.subarray(3,3+b.length)); if(new WebAssembly.Instance(sliced,{env:{inc(x){return x}}}).exports.run(9)!==9)return false;
 let invalid=false; try{new WebAssembly.Module(new Uint8Array([0,97,115,109,1,0,0,0,10,4,1,2,0,255]))}catch(e){invalid=true} if(!invalid)return false;
 let mem=false; try{new WebAssembly.Module(new Uint8Array([0,97,115,109,1,0,0,0,2,12,1,3,101,110,118,3,109,101,109,2,0,1]))}catch(e){mem=String(e).includes('env.mem')} if(!mem)return false;
 let nested=new WebAssembly.Instance(mod,{env:{inc(x){return x===0?1:nested.exports.run(x-1)+1}}});
 if(nested.exports.run.apply(null,[3])!==4)return false;
 let stopped=false;try{nested.exports.run(100)}catch(e){stopped=String(e).includes('nested WASM')}
 if(!stopped||nested.exports.run(1)!==2)return false;
 WebAssembly.instantiateStreaming(Promise.resolve({ok:true,arrayBuffer:async()=>b.buffer}),
    {env:{inc:x=>x+1}}).then(pair=>{globalThis.streamed=pair.instance.exports.run(41)});
 if(!WebAssembly.validate(b) || WebAssembly.validate(b.slice(0,6)))return false;
 globalThis.savedWasm=f;
 return true;
 })())JS");
  JSGarbageCollect(c);
  run(c, "savedWasm(8)===12 && streamed===42");
  if (argc > 1) {
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<char> data((std::istreambuf_iterator<char>(f)), {});
    if (data.empty()) {
      std::fprintf(stderr, "sample not found or empty\n");
      return 1;
    }
    auto buffer = JSObjectMakeArrayBufferWithBytesNoCopy(
        c, data.data(), data.size(), nullptr, nullptr, &ex);
    if (ex)
      return 1;
    JSStringRef key = JSStringCreateWithUTF8CString("sampleBuffer");
    JSObjectSetProperty(c, JSContextGetGlobalObject(c), key, buffer, 0, &ex);
    JSStringRelease(key);
    if (ex)
      return 1;
    run(c,
        "new WebAssembly.Module(sampleBuffer) instanceof WebAssembly.Module");
    JSGlobalContextRelease(c);
  } else
    JSGlobalContextRelease(c);
  std::puts("wasm3 JSC integration passed");
}
