// MV's pixi-picture renderer draws immediately, so each picture can use a
// different uniform without splitting a batch. MZ already has a color filter.
const vertex = `
attribute vec2 aVertexPosition;
attribute vec2 aTextureCoord;
uniform mat3 projectionMatrix;
varying vec2 vTextureCoord;
%SPRITE_UNIFORMS%
void main() {
  gl_Position = vec4((projectionMatrix * vec3(aVertexPosition, 1.0)).xy, 0.0, 1.0);
  %SPRITE_CODE%
}`;

// Match MV's copy -> lighter -> difference -> destination-in sequence.
// Uploaded textures are premultiplied. The final mask uses source alpha,
// while sprite opacity and scene tint are applied by pixi-picture's uColor.
const fragment = `
varying vec2 vTextureCoord;
uniform sampler2D uSampler[2];
uniform vec4 uColor;
uniform vec3 uTone;
%SPRITE_UNIFORMS%
void main() {
  %SPRITE_CODE%
  vec4 pixel = texture2D(uSampler[0], textureCoord);
  vec3 rgb = clamp(pixel.rgb + uTone, 0.0, 1.0);
  gl_FragColor = vec4(rgb * pixel.a, pixel.a) * uColor;
}`;

export class PicturePass {
  gpu = 0;
  equalTone = 0;
  switches = 0;
  switchMaxMs = 0;
  merged = 0;
  raster = 0;
  private depth = 0;
  beginUpdate() { this.depth++; }
  endUpdate() { this.depth--; }

  install(g: any) {
    const proto = g.Sprite_Picture?.prototype;
    if (!proto || !g.Sprite || !['setColorTone', '_refresh', '_needsTint', '_renderWebGL', '_renderCanvas',
      '_createTinter', '_executeTint'].every(k => typeof proto[k] === 'function' && proto[k] === g.Sprite.prototype[k]) ||
      !Object.isExtensible(proto)) return;
    const { _refresh, _needsTint, _renderWebGL, _renderCanvas } = proto;
    const pass = this;
    const pending = new WeakSet<object>();
    const accelerated = new WeakSet<object>();
    const shaders = new WeakMap<object, any>();
    let changing: any, bypass: any;

    function shaderFor(renderer: any, sprite: any) {
      const plugin = renderer?.plugins?.picture;
      const Shader = g.PIXI?.extras?.PictureShader;
      if (!plugin || !Shader || !renderer.gl || !plugin.normalShader?.[0] ||
          typeof plugin._renderNormal !== 'function' || typeof renderer.bindVao !== 'function' ||
          sprite.pluginName !== 'sprite' || !sprite._isPicture || sprite.blendMode !== 0 || sprite.tileTransform ||
          sprite._blendColor?.[3] !== 0 || sprite._colorTone?.[3] !== 0 || !sprite._bitmap?.isReady() ||
          sprite._bitmap.baseTexture?.premultipliedAlpha !== true || !g.Graphics?.canUseDifferenceBlend?.()) return null;
      // Context restoration recreates normalShader. Never reuse old GL handles.
      const key = plugin.normalShader[0];
      if (shaders.has(key)) return shaders.get(key);
      let shader;
      try {
        renderer.flush?.();
        renderer.bindVao(null);
        shader = new Shader(renderer.gl, vertex, fragment, 0);
        if (shader.uniforms?.uTone?.length !== 3) throw new Error('Missing tone uniform');
      } catch {
        shader = null;
      } finally {
        // Shader construction binds a program directly, outside Pixi's cache.
        renderer._activeShader = null;
      }
      shaders.set(key, shader);
      return shader;
    }

    const load = proto.loadBitmap;
    if (typeof load === 'function') proto.loadBitmap = function () {
      const start = performance.now();
      try { return load.apply(this, arguments); } finally {
        pass.switches++;
        pass.switchMaxMs = Math.max(pass.switchMaxMs, performance.now() - start);
      }
    };
    // Skip only the stock setter's no-op case. A plugin setter must still
    // observe calls. Preserve real transitions and the deferred GPU path.
    const stockTone = Function.prototype.toString.call(proto.setColorTone).replace(/\s/g, '').includes('if(!this._colorTone.equals(tone)){this._colorTone=tone.clone();this._refresh();}');
    // Keep every logical tone assignment, including calls observed by plugins.
    // Only defer the visual refresh it triggers. Any unrelated refresh (frame,
    // bitmap or blend color) still runs synchronously and supersedes the pending one.
    for (const key of ['setColorTone', 'setBlendColor']) {
      const setter = proto[key];
      if (typeof setter !== 'function' || setter !== g.Sprite.prototype[key]) continue;
      proto[key] = function () {
        const tone = arguments[0];
        if (stockTone && key === 'setColorTone' && Array.isArray(tone) && tone.length === 4 &&
            this._colorTone?.length === 4 && this._colorTone[0] === tone[0] && this._colorTone[1] === tone[1] &&
            this._colorTone[2] === tone[2] && this._colorTone[3] === tone[3]) {
          pass.equalTone++;
          return;
        }
        if (!pass.depth) return setter.apply(this, arguments);
        const previous = changing;
        changing = this;
        try { return setter.apply(this, arguments); }
        finally { changing = previous; }
      };
    }
    proto._refresh = function () {
      if (changing === this) {
        if (pending.has(this)) pass.merged++;
        pending.add(this);
        return;
      }
      pending.delete(this);
      accelerated.delete(this);
      return _refresh.apply(this, arguments);
    };
    proto._needsTint = function () { return bypass === this ? false : _needsTint.apply(this, arguments); };

    function prepare(sprite: any, renderer?: any) {
      if (!pending.has(sprite) && !accelerated.has(sprite)) return null;
      const shader = renderer && _needsTint.call(sprite) && shaderFor(renderer, sprite);
      if (shader) {
        pending.delete(sprite);
        if (!accelerated.has(sprite)) {
          const previous = bypass;
          bypass = sprite;
          try { _refresh.call(sprite); }
          finally { bypass = previous; }
          accelerated.add(sprite);
        }
        return shader;
      }
      if (_needsTint.call(sprite)) pass.raster++;
      sprite._refresh();
      return null;
    }
    proto._renderCanvas = function () {
      prepare(this);
      return _renderCanvas.apply(this, arguments);
    };
    proto._renderWebGL = function (renderer: any) {
      const shader = prepare(this, renderer);
      if (!shader) return _renderWebGL.apply(this, arguments);
      const plugin = renderer.plugins.picture;
      const normal = plugin._renderNormal;
      const picture = this;
      // Scope the replacement to this draw. Offscreen snapshots and unrelated
      // pictures must see their own tone, even when rendering within a tick.
      plugin._renderNormal = function (sprite: any, original: any) {
        if (sprite !== picture) return normal.call(this, sprite, original);
        renderer.bindShader(shader);
        const tone = sprite._colorTone;
        const values = shader.uniforms.uTone;
        for (let i = 0; i < 3; ++i) values[i] = Math.sign(tone[i]) * Math.round(Math.abs(tone[i])) / 255;
        shader.uniforms.uTone = values;
        pass.gpu++;
        return normal.call(this, sprite, shader);
      };
      try { return _renderWebGL.apply(this, arguments); }
      finally { plugin._renderNormal = normal; }
    };
  }
}
