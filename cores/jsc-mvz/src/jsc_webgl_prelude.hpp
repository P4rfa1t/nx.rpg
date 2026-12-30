#pragma once
namespace nxrpg::jsc_mvz {
inline constexpr auto webglPrelude=R"JS(
(function(g,call){
  const constants=call('gl.constants');
  class WebGL2RenderingContext {}
  Object.assign(WebGL2RenderingContext,constants);
  Object.assign(WebGL2RenderingContext.prototype,constants);
  g.WebGLRenderingContext=g.WebGL2RenderingContext=WebGL2RenderingContext;
  const gl=new WebGL2RenderingContext();
  Object.assign(gl,{canvas:g.screen,drawingBufferWidth:g.screen.width,drawingBufferHeight:g.screen.height});
  let active=false;
  g.__nx_create_webgl2=function(){
    if(g.screen._c2d)return null;
    if(!active)active=call('gl.activate');
    return active?gl:null;
  };
  const context=g.screen.getContext.bind(g.screen);
  g.screen.getContext=t=>active&&String(t).toLowerCase()==='2d'?null:context(t);
  const native=(name,...args)=>call('gl.'+name,...args);
  const ids=new WeakMap(),objects={};
  function id(kind,obj){
    if(obj==null)return 0;
    const record=ids.get(obj);
    if(!record||record.kind!==kind||record.deleted)throw new TypeError('Invalid WebGL'+kind);
    return record.id;
  }
  for(const kind of ['Buffer','VertexArray','Framebuffer','Renderbuffer','Texture','Program','Shader']){
    const type=g['WebGL'+(kind==='VertexArray'?'VertexArrayObject':kind)]=class {};
    const table=objects[kind]=new Map();
    gl['create'+kind]=(...args)=>{
      const key=native('create'+kind,...args); if(!key)return null;
      const o=new type();ids.set(o,{kind,id:key,deleted:false});table.set(key,o);return o;
    };
    gl['delete'+kind]=o=>{if(!o||ids.get(o)?.deleted)return;const key=id(kind,o);
      native('delete'+kind,key);ids.get(o).deleted=true;table.delete(key);};
    gl['is'+kind]=o=>ids.get(o)?.kind===kind&&!ids.get(o).deleted&&!!native('is'+kind,id(kind,o));
    if(kind==='VertexArray')gl.bindVertexArray=o=>native('bindVertexArray',id(kind,o));
    else if(kind!=='Program'&&kind!=='Shader')gl['bind'+kind]=(t,o)=>native('bind'+kind,t,id(kind,o));
  }
  for(const name of `viewport scissor clearColor clearDepth clearStencil clear enable disable isEnabled blendFunc blendFuncSeparate blendEquation blendEquationSeparate blendColor colorMask depthMask depthFunc depthRange cullFace frontFace lineWidth polygonOffset stencilFunc stencilFuncSeparate stencilMask stencilMaskSeparate stencilOp stencilOpSeparate pixelStorei hint flush finish getError getTexParameter getBufferParameter sampleCoverage getShaderPrecisionFormat enableVertexAttribArray disableVertexAttribArray vertexAttribPointer vertexAttribIPointer vertexAttribDivisor vertexAttrib1f vertexAttrib2f vertexAttrib3f vertexAttrib4f activeTexture texParameteri texParameterf generateMipmap texStorage2D copyTexSubImage2D checkFramebufferStatus renderbufferStorage renderbufferStorageMultisample blitFramebuffer drawArrays drawElements drawArraysInstanced drawElementsInstanced`.split(' '))
    gl[name]=(...args)=>native(name,...args);
  for(const name of ['shaderSource','compileShader','getShaderParameter','getShaderInfoLog'])gl[name]=(s,...args)=>native(name,id('Shader',s),...args);
  for(const name of ['linkProgram','validateProgram','useProgram','getProgramParameter','getProgramInfoLog','bindAttribLocation','getAttribLocation','getActiveAttrib','getActiveUniform'])gl[name]=(p,...args)=>native(name,id('Program',p),...args);
  for(const name of ['attachShader','detachShader'])gl[name]=(p,s)=>native(name,id('Program',p),id('Shader',s));
  gl.framebufferTexture2D=(t,a,u,o,l)=>native('framebufferTexture2D',t,a,u,id('Texture',o),l);
  gl.framebufferRenderbuffer=(t,a,u,o)=>native('framebufferRenderbuffer',t,a,u,id('Renderbuffer',o));
  const locations=new WeakMap();g.WebGLUniformLocation=class {};
  gl.getUniformLocation=(p,name)=>{const loc=native('getUniformLocation',id('Program',p),name);if(loc<0)return null;
    const obj=new WebGLUniformLocation();locations.set(obj,loc);return obj;};
  function range(a,start=0,len=0){
    if(start===0&&len===0)return a;
    if(!ArrayBuffer.isView(a)||start<0||len<0||start+(len||0)>a.length)throw new RangeError('Invalid view');
    return a.subarray(start,len?start+len:undefined);
  }
  for(let i=1;i<=4;i++){
    for(const type of ['i','f']){
      const name='uniform'+i+type,T=type==='i'?Int32Array:Float32Array;
      // Web IDL GLint conversion also applies to PIXI sampler arrays.
      gl[name]=(l,...v)=>{
        if(l==null)return;
        if(type==='i')for(let j=0;j<i;j++)v[j]=v[j]|0;
        native(name,locations.get(l),...v);
      };
      gl[name+'v']=(l,v,start,len)=>{if(l!=null)native(name+'v',locations.get(l),range(v instanceof T?v:new T(v),start,len))};
    }
    if(i>=2)gl['uniformMatrix'+i+'fv']=(l,tr,v,start,len)=>{if(l!=null)native('uniformMatrix'+i+'fv',locations.get(l),!!tr,range(v instanceof Float32Array?v:new Float32Array(v),start,len))};
  }
  gl.drawBuffers=v=>native('drawBuffers',new Uint32Array(v));
  gl.bufferData=(t,v,u,start,len)=>native('bufferData',t,range(v,start,len),u);
  gl.bufferSubData=(t,o,v,start,len)=>native('bufferSubData',t,o,range(v,start,len));
  gl.readPixels=(x,y,w,h,f,t,v,offset)=>native('readPixels',x,y,w,h,f,t,range(v,offset));
  const handle=src=>src?.__imgId||src?.__canvasId;
  gl.nxrpgUploadImage=(src,sub)=>handle(src)?native('nativeImage',handle(src),!!sub):0;
  for(const sub of [false,true]){
    const name=sub?'texSubImage2D':'texImage2D';
    gl[name]=(...args)=>{
      if(args.length===(sub?7:6)){
        const src=args.pop();const h=handle(src);
        if(h)return native('imageSource',sub,h,...args);
        if(!src?.data)throw new TypeError('Invalid texture source');
        args.splice(sub?4:3,0,src.width,src.height,...(sub?[]:[0]));args.push(src.data);
      }
      if(args.length===10){const offset=args.pop();args[8]=range(args[8],offset)}
      return native(name,...args);
    };
  }
  gl.getInternalformatParameter=(target,format,pname)=>{
    const samples=native('getInternalformatParameter',target,format,pname);
    return samples===null?null:new Int32Array(samples);
  };
  gl.isContextLost=()=>false;
  gl.getContextAttributes=()=>({alpha:true,depth:native('getParameter',gl.DEPTH_BITS)>0,stencil:native('getParameter',gl.STENCIL_BITS)>0,antialias:false,premultipliedAlpha:true,preserveDrawingBuffer:false});
  const bindings=new Map([[0x8894,'Buffer'],[0x8895,'Buffer'],[0x8ca6,'Framebuffer'],[0x8caa,'Framebuffer'],[0x8ca7,'Renderbuffer'],[0x8b8d,'Program'],[0x8069,'Texture'],[0x8514,'Texture'],[0x85b5,'VertexArray']]);
  gl.getParameter=p=>{const v=native('getParameter',p);if(bindings.has(p))return objects[bindings.get(p)].get(v)||null;
    if(Array.isArray(v)){if(p===gl.COLOR_WRITEMASK)return v;return [gl.VIEWPORT,gl.SCISSOR_BOX,gl.MAX_VIEWPORT_DIMS].includes(p)?new Int32Array(v):new Float32Array(v)}return v;};
  const ext={OES_vertex_array_object:{bindVertexArrayOES:gl.bindVertexArray,createVertexArrayOES:gl.createVertexArray,deleteVertexArrayOES:gl.deleteVertexArray,isVertexArrayOES:gl.isVertexArray,VERTEX_ARRAY_BINDING_OES:0x85b5},
    ANGLE_instanced_arrays:{drawArraysInstancedANGLE:gl.drawArraysInstanced,drawElementsInstancedANGLE:gl.drawElementsInstanced,vertexAttribDivisorANGLE:gl.vertexAttribDivisor,VERTEX_ATTRIB_ARRAY_DIVISOR_ANGLE:0x88fe},
    OES_element_index_uint:{},OES_standard_derivatives:{FRAGMENT_SHADER_DERIVATIVE_HINT_OES:0x8b8b},OES_texture_float:{},
    WEBGL_depth_texture:{UNSIGNED_INT_24_8_WEBGL:0x84fa},EXT_blend_minmax:{MIN_EXT:gl.MIN,MAX_EXT:gl.MAX},
    WEBGL_draw_buffers:{drawBuffersWEBGL:gl.drawBuffers,COLOR_ATTACHMENT0_WEBGL:gl.COLOR_ATTACHMENT0,MAX_DRAW_BUFFERS_WEBGL:gl.MAX_DRAW_BUFFERS}};
  gl.getExtension=name=>Object.hasOwnProperty.call(ext,name)?ext[name]:null;
  gl.getSupportedExtensions=()=>Object.keys(ext);
})(globalThis,__nx_canvas);
)JS";
}
