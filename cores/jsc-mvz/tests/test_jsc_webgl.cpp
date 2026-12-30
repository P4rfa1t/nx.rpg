#include <cstdio>

#include "jsc_mvz/jsc_canvas.hpp"
#ifdef __SWITCH__
#include "horizon_bench_common.hpp"
#else
#include <EGL/egl.h>
#endif
using namespace nxrpg::jsc_mvz;
namespace {
constexpr auto exercise = R"JS(
(()=>{
 const gl=screen.getContext('webgl2');function check(v,msg){if(!v)throw Error(msg+' GL '+gl.getError())}
 const expected=`viewport scissor clearColor clearDepth clearStencil clear enable disable isEnabled blendFunc blendFuncSeparate blendEquation blendEquationSeparate blendColor colorMask depthMask depthFunc depthRange cullFace frontFace lineWidth polygonOffset stencilFunc stencilFuncSeparate stencilMask stencilMaskSeparate stencilOp stencilOpSeparate pixelStorei hint flush finish getError isContextLost isBuffer isTexture isFramebuffer isRenderbuffer isProgram isShader getTexParameter getBufferParameter sampleCoverage getContextAttributes getShaderPrecisionFormat getParameter getExtension getSupportedExtensions createBuffer deleteBuffer bindBuffer bufferData bufferSubData createVertexArray deleteVertexArray bindVertexArray isVertexArray enableVertexAttribArray disableVertexAttribArray vertexAttribPointer vertexAttribIPointer vertexAttribDivisor vertexAttrib1f vertexAttrib2f vertexAttrib3f vertexAttrib4f createShader deleteShader shaderSource compileShader getShaderParameter getShaderInfoLog createProgram deleteProgram attachShader detachShader linkProgram validateProgram useProgram getProgramParameter getProgramInfoLog bindAttribLocation getAttribLocation getUniformLocation getActiveAttrib getActiveUniform uniform1i uniform2i uniform3i uniform4i uniform1f uniform2f uniform3f uniform4f uniform1fv uniform2fv uniform3fv uniform4fv uniform1iv uniform2iv uniform3iv uniform4iv uniformMatrix2fv uniformMatrix3fv uniformMatrix4fv createTexture deleteTexture activeTexture bindTexture texParameteri texParameterf generateMipmap texStorage2D copyTexSubImage2D texImage2D texSubImage2D nxrpgUploadImage createFramebuffer deleteFramebuffer bindFramebuffer framebufferTexture2D framebufferRenderbuffer checkFramebufferStatus createRenderbuffer deleteRenderbuffer bindRenderbuffer renderbufferStorage renderbufferStorageMultisample blitFramebuffer readPixels drawArrays drawElements drawArraysInstanced drawElementsInstanced drawBuffers`;
 for(const method of expected.split(' '))check(typeof gl[method]==='function','missing '+method);
 check(gl instanceof WebGL2RenderingContext && screen.getContext('webgl')===gl,'context');
 check(!screen.getContext('2d') && gl.getParameter(gl.MAX_TEXTURE_SIZE)>=1024,'caps');
 check(gl.getExtension('OES_vertex_array_object') && !gl.getExtension('NOT_AN_EXTENSION'),'extensions');
 const compile=(type,code)=>{const s=gl.createShader(type);gl.shaderSource(s,code);gl.compileShader(s);return s};
 const samples=gl.getInternalformatParameter(gl.RENDERBUFFER,gl.RGBA8,gl.SAMPLES);
 check(samples instanceof Int32Array && samples.every(n=>n>0 && n<=gl.getParameter(gl.MAX_SAMPLES)), 'sample counts');
 check(gl.getInternalformatParameter(gl.TEXTURE_2D,gl.RGBA8,gl.SAMPLES)===null && gl.getError()===gl.INVALID_ENUM, 'sample target');
 const bad=compile(gl.VERTEX_SHADER,'not a shader');check(!gl.getShaderParameter(bad,gl.COMPILE_STATUS)&&gl.getShaderInfoLog(bad).length,'bad shader');gl.deleteShader(bad);
 const program=gl.createProgram();
 for(const s of [compile(gl.VERTEX_SHADER,'attribute vec2 pos; void main(){gl_Position=vec4(pos,0.,1.);}'),
   compile(gl.FRAGMENT_SHADER,'precision mediump float; uniform vec4 tint; uniform int unitIndex; void main(){gl_FragColor=unitIndex==0?tint:vec4(0.0); }')]){
   check(gl.getShaderParameter(s,gl.COMPILE_STATUS),gl.getShaderInfoLog(s));gl.attachShader(program,s);gl.deleteShader(s);
 }
 gl.bindAttribLocation(program,0,'pos');gl.linkProgram(program);check(gl.getProgramParameter(program,gl.LINK_STATUS),gl.getProgramInfoLog(program));
 gl.useProgram(program);check([0,1].some(i=>gl.getActiveUniform(program,i).name==='tint'),'reflection');
 const unit=gl.getUniformLocation(program,'unitIndex');check(unit!==null,'int location');
 gl.uniform1i(unit,1);gl.uniform1i(unit,new Int32Array([0,1]));
 gl.uniform4fv(gl.getUniformLocation(program,'tint'),new Float32Array([7,1,0,0,1]).subarray(1));
 const vao=gl.createVertexArray();gl.bindVertexArray(vao);const b=gl.createBuffer();gl.bindBuffer(gl.ARRAY_BUFFER,b);
 gl.bufferData(gl.ARRAY_BUFFER,new Float32Array([3,-1,-1,3,-1,-1,3]).subarray(1),gl.STATIC_DRAW);
 check(gl.getParameter(gl.ARRAY_BUFFER_BINDING)===b && gl.getBufferParameter(gl.ARRAY_BUFFER,gl.BUFFER_SIZE)===24,'buffer view');
 gl.enableVertexAttribArray(0);gl.vertexAttribPointer(0,2,gl.FLOAT,false,0,0);
 const index=gl.createBuffer();gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER,index);gl.bufferData(gl.ELEMENT_ARRAY_BUFFER,new Uint16Array([0,1,2]),gl.STATIC_DRAW);
 const tex=gl.createTexture();gl.bindTexture(gl.TEXTURE_2D,tex);gl.texParameteri(gl.TEXTURE_2D,gl.TEXTURE_MIN_FILTER,gl.NEAREST);
 gl.texImage2D(gl.TEXTURE_2D,0,gl.RGBA,8,8,0,gl.RGBA,gl.UNSIGNED_BYTE,null);
 const fbo=gl.createFramebuffer();gl.bindFramebuffer(gl.FRAMEBUFFER,fbo);gl.framebufferTexture2D(gl.FRAMEBUFFER,gl.COLOR_ATTACHMENT0,gl.TEXTURE_2D,tex,0);
 check(gl.checkFramebufferStatus(gl.FRAMEBUFFER)===gl.FRAMEBUFFER_COMPLETE,'FBO');
 gl.viewport(0,0,8,8);gl.clearColor(0,0,0,1);gl.clear(gl.COLOR_BUFFER_BIT);gl.drawElements(gl.TRIANGLES,3,gl.UNSIGNED_SHORT,0);
 function pixel(x,y){const b=new Uint8Array(8);gl.readPixels(x,y,1,1,gl.RGBA,gl.UNSIGNED_BYTE,b.subarray(4));check(!b[0],'offset');return b.subarray(4).join(',')}
 check(pixel(4,4)==='255,0,0,255','triangle');
 if(typeof WebAssembly==='object' && WebAssembly.Memory){
   const mem=new WebAssembly.Memory({initial:1,maximum:2});
   const view=new Uint8Array(mem.buffer,16,4);
   gl.readPixels(4,4,1,1,gl.RGBA,gl.UNSIGNED_BYTE,view);
   check(view.join(',')==='255,0,0,255'&&new Uint8Array(mem.buffer)[0]===0,'wasm view offset');
   check(mem.grow(1)===1&&new Uint8Array(mem.buffer)[16]===255,'wasm growth after readback');
 }
 const src=new OffscreenCanvas(2,2),c=src.getContext('2d');c.fillStyle='#00ff00';c.fillRect(0,0,2,2);
 check(gl.nxrpgUploadImage(src,true)===1&&pixel(0,0)==='0,255,0,255'&&pixel(6,6)==='255,0,0,255','atlas');
 gl.bindFramebuffer(gl.FRAMEBUFFER,null);
 check(gl.nxrpgUploadImage(src,false)===1&&gl.nxrpgUploadImage(src,true)===3,'unchanged');
 c.fillStyle='#0000ff';c.fillRect(0,0,1,1);check(gl.nxrpgUploadImage(src,true)===1,'dirty');
 gl.bindFramebuffer(gl.FRAMEBUFFER,fbo);check(pixel(0,0)==='0,0,255,255'&&pixel(1,1)==='0,255,0,255','pixel update');
 let rejected=false;try{gl.readPixels(0,0,2,2,gl.RGBA,gl.UNSIGNED_BYTE,new Uint8Array(4))}catch(e){rejected=true}check(rejected,'short buffer');
 gl.bindFramebuffer(gl.FRAMEBUFFER,null);gl.deleteFramebuffer(fbo);gl.deleteTexture(tex);check(!gl.isTexture(tex),'deletion');src.close();
 gl.viewport(0,0,1280,720);gl.uniform4f(gl.getUniformLocation(program,'tint'),0.05,0.7,0.35,1);gl.drawArrays(gl.TRIANGLES,0,3);
 check(gl.getError()===gl.NO_ERROR,'final');return true;
})()
)JS";
int run() {
#ifdef __SWITCH__
  bench::Report report("jsc-gl");
  report.line("starting GLES3");
  auto gfx = create_gles3_gfx_backend(nwindowGetDefault());
#else
  auto gfx = create_null_gfx_backend();
#endif
  if (!gfx || !gfx->initialize(1280, 720, true)) return 2;
  IsolatedPixelPool pool(16 << 20);
  FontRegistry fonts;
  auto decoder = create_wuffs_image_decoder();
  auto js = create_jsc_canvas_engine({pool, fonts, *decoder, *gfx});
  if (!js || !js->initialize({.kind = JsEngineKind::Jsc,
                              .enable_baseline_jit = false,
                              .enable_wasm = false}))
    return 3;
  auto result = js->eval_script(exercise, "gl-test.js");
  bool ok = result.ok && result.value_utf8 == "true" && js->flush_screen() &&
            !js->flush_screen() && gfx->present();
  fprintf(stderr, "WebGL %s %s\n", ok ? "pass" : "fail",
          result.exception_utf8.c_str());
#ifdef __SWITCH__
  report.line(ok ? "PASS" : "FAIL " + result.exception_utf8);
  padConfigureInput(1, HidNpadStyleSet_NpadStandard);
  PadState pad;
  padInitializeDefault(&pad);
  while (ok && appletMainLoop()) {
    padUpdate(&pad);
    if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
    svcSleepThread(16000000);
  }
#endif
  js.reset();
  gfx->shutdown();
  return ok && !pool.stats().live_allocations ? 0 : 4;
}
}  // namespace
int main() {
#ifndef __SWITCH__
  auto d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (!eglInitialize(d, nullptr, nullptr)) return 5;
  EGLint attrs[] = {EGL_SURFACE_TYPE,
                    EGL_PBUFFER_BIT,
                    EGL_RENDERABLE_TYPE,
                    EGL_OPENGL_ES3_BIT,
                    EGL_RED_SIZE,
                    8,
                    EGL_GREEN_SIZE,
                    8,
                    EGL_BLUE_SIZE,
                    8,
                    EGL_ALPHA_SIZE,
                    8,
                    EGL_NONE};
  EGLConfig cfg;
  EGLint count = 0;
  if (!eglChooseConfig(d, attrs, &cfg, 1, &count) || count != 1) return 6;
  EGLint size[] = {EGL_WIDTH, 1280, EGL_HEIGHT, 720, EGL_NONE},
         version[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
  auto surface = eglCreatePbufferSurface(d, cfg, size);
  auto ctx = eglCreateContext(d, cfg, EGL_NO_CONTEXT, version);
  if (!surface || !ctx || !eglMakeCurrent(d, surface, surface, ctx)) return 7;
#endif
  if (!GeneralHeap::initialize()) return 1;
  int rc = run();
  GeneralHeap::finalize();
#ifndef __SWITCH__
  eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
  eglDestroyContext(d, ctx);
  eglDestroySurface(d, surface);
  eglTerminate(d);
#endif
  return rc;
}
