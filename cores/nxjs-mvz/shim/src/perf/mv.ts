// Only replace known MV implementations. Preserve plugin overrides and MZ.
function body(fn: unknown): string {
  return typeof fn === 'function' ? Function.prototype.toString.call(fn).replace(/\s/g, '') : '';
}

export class MvPass {
  paced = 0;
  skipped = 0;
  prevented = 0;
  private recovered = false;
  queued = 0;
  maxTicks = 0;
  directBlits = 0;
  emptyParts = 0;
  idlePictures = 0;
  tintSized = 0;

  // Install on the engine primitive before plugins take aliases. Wrappers
  // still run normally and may adjust source rectangles or replace blt.
  installBlit(g: any) {
    const stats = this, b = g.Bitmap?.prototype;
    const getter = b && Object.getOwnPropertyDescriptor(b, '_canvas')?.get;
    if (body(getter) !== 'function(){if(!this.__canvas)this._createCanvas();returnthis.__canvas;}') return;
    if (body(b?.blt) === "function(source,sx,sy,sw,sh,dx,dy,dw,dh){dw=dw||sw;dh=dh||sh;if(sx>=0&&sy>=0&&sw>0&&sh>0&&dw>0&&dh>0&&sx+sw<=source.width&&sy+sh<=source.height){this._context.globalCompositeOperation='source-over';this._context.drawImage(source._canvas,sx,sy,sw,sh,dx,dy,dw,dh);this._setDirty();}}") {
      const blt = b.blt;
      b.blt = function (source: any, sx: number, sy: number, sw: number, sh: number,
                        dx: number, dy: number, dw: number, dh: number) {
        const image = source?._image;
        if (!image?.complete || !image.nativeImg || source.__canvas || source === this ||
            source._loadingState !== 'loaded' || Object.getPrototypeOf(source) !== b ||
            source.__baseTexture?.source !== image || image.width !== source.width || image.height !== source.height ||
            Object.hasOwn(source, '_canvas') || Object.getOwnPropertyDescriptor(b, '_canvas')?.get !== getter) return blt.apply(this, arguments);
        dw = dw || sw; dh = dh || sh;
        if (sx >= 0 && sy >= 0 && sw > 0 && sh > 0 && dw > 0 && dh > 0 &&
            sx + sw <= source.width && sy + sh <= source.height) {
          this._context.globalCompositeOperation = 'source-over';
          this._context.drawImage(image, sx, sy, sw, sh, dx, dy, dw, dh);
          this._setDirty();
          stats.directBlits++;
        }
      };
    }
  }

  runFrame(manager: any) {
    const now = manager._getTimeInMsWithoutMobileSafari();
    const elapsed = Math.max(0, Math.min((now - manager._currentTime) / 1000, 0.25));
    manager._currentTime = now;
    // Keep MV's 250ms ceiling for new wall time. Retain previously queued
    // steps, but don't grow the backlog forever on sustained overload.
    manager._accumulator += Math.min(elapsed, Math.max(manager._deltaTime, 0.25 - manager._accumulator));
    let count = 0;
    const start = performance.now();
    while (manager._accumulator >= manager._deltaTime) {
      manager.updateInputData();
      manager.changeScene();
      manager.updateScene();
      manager._accumulator -= manager._deltaTime;
      count++;
      // Interleave recovery with single-step frames. Never pay the
      // entire backlog in consecutive bursts, even after a map load.
      if (count >= 2 || this.recovered || performance.now() - start >= 8) break;
    }
    this.recovered = count > 1;
    this.maxTicks = Math.max(this.maxTicks, count);
    this.queued = Math.floor(manager._accumulator / manager._deltaTime);
    if (this.queued > 0) this.paced++;
    manager.renderScene();
    manager.requestUpdate();
  }

  // Install on the stock primitive before plugins capture it. Never replace a
  // plugin wrapper, change the accumulator or consume externally requested skips.
  installRender(g: any, paced: boolean) {
    const graphics = g.Graphics, render = graphics?.render, stats = this;
    const stock = 'function(stage){if(this._skipCount<=0){varstartTime=Date.now();if(stage){this._renderer.render(stage);if(this._renderer.gl&&this._renderer.gl.flush){this._renderer.gl.flush();}}varendTime=Date.now();varelapsed=endTime-startTime;this._skipCount=Math.min(Math.floor(elapsed/15),this._maxSkip);this._rendered=true;}else{this._skipCount--;this._rendered=false;}this.frameCount++;}';
    const source = body(render);
    if (source !== stock && !(paced && source === stock.replace('<=0', '===0'))) return;
    if (!Object.getOwnPropertyDescriptor(graphics, 'render')?.writable) return;
    graphics.render = function (stage: any) {
      const result = render.call(this, stage);
      if (!this._rendered) stats.skipped++;
      else if (this._maxSkip === 3 && this._skipCount > 0) {
        // On JSC avoid one speculative skip, not the entire recovery period.
        // Keep stock pacing when multiple logic steps are already overdue.
        const manager = g.SceneManager;
        const behind = manager?._deltaTime > 0 && manager._accumulator >= 2 * manager._deltaTime;
        const avoid = paced ? (behind ? 0 : 1) : this._skipCount;
        stats.prevented += avoid;
        this._skipCount -= avoid;
      }
      return result;
    };
  }

  install(g: any) {
    const m = g.SceneManager, stats = this;
    if (body(m?.updateMain) === 'function(){if(Utils.isMobileSafari()){this.changeScene();this.updateScene();}else{varnewTime=this._getTimeInMsWithoutMobileSafari();varfTime=(newTime-this._currentTime)/1000;if(fTime>0.25)fTime=0.25;this._currentTime=newTime;this._accumulator+=fTime;while(this._accumulator>=this._deltaTime){this.updateInputData();this.changeScene();this.updateScene();this._accumulator-=this._deltaTime;}}this.renderScene();this.requestUpdate();}') {
      const original = m.updateMain;
      m.updateMain = function () {
        if (g.Utils.isMobileSafari() || !(this._deltaTime > 0)) return original.apply(this, arguments);
        stats.runFrame(this);
      };
    }

    this.installRender(g, g.__nxJscRuntime === true);
    this.installBlit(g);
    // A cached windowskin fires its load listener synchronously, before
    // Window_Base.move assigns the real geometry. The move repaints all parts.
    const win = g.Window?.prototype, base = g.Window_Base?.prototype;
    if (base?.loadWindowskin && body(win?._onWindowskinLoad) === 'function(){this._refreshAllParts();}' &&
        body(win?.move).includes('this._height=height||0;this._refreshAllParts();')) {
      const load = base.loadWindowskin, refresh = win._onWindowskinLoad;
      const loading = new WeakSet<object>();
      base.loadWindowskin = function () {
        loading.add(this);
        try { return load.apply(this, arguments); } finally { loading.delete(this); }
      };
      win._onWindowskinLoad = function () {
        if (loading.has(this) && this._width === 0 && this._height === 0 && this.move === win.move) {
          stats.emptyParts++;
          return;
        }
        return refresh.apply(this, arguments);
      };
    }

    const sprite = g.Sprite?.prototype, picture = g.Sprite_Picture?.prototype;
    if (body(sprite?._createTinter) === "function(w,h){if(!this._canvas){this._canvas=document.createElement('canvas');this._context=this._canvas.getContext('2d');}this._canvas.width=w;this._canvas.height=h;if(!this._tintTexture){this._tintTexture=newPIXI.BaseTexture(this._canvas);}this._tintTexture.width=w;this._tintTexture.height=h;this._tintTexture.scaleMode=this._bitmap.baseTexture.scaleMode;}") {
      const tint = sprite._createTinter;
      sprite._createTinter = function (w: number, h: number) {
        if (!this._canvas && w > 0 && h > 0) {
          const canvas = g.document.createElement('canvas');
          canvas.width = w; canvas.height = h;
          this._context = canvas.getContext('2d');
          this._canvas = canvas;
          stats.tintSized++;
        }
        return tint.apply(this, arguments);
      };
    }
    if (body(picture?.updateBitmap) === "function(){varpicture=this.picture();if(picture){varpictureName=picture.name();if(this._pictureName!==pictureName){this._pictureName=pictureName;this.loadBitmap();}this.visible=true;}else{this._pictureName='';this.bitmap=null;this.visible=false;}}") {
      picture.updateBitmap = function () {
        const p = this.picture();
        if (p) {
          const name = p.name();
          if (this._pictureName !== name) { this._pictureName = name; this.loadBitmap(); }
          this.visible = true;
        } else if (this.visible === false && this._pictureName === '' && this.bitmap === null) {
          stats.idlePictures++;
        } else {
          this._pictureName = ''; this.bitmap = null; this.visible = false;
        }
      };
    }
  }
}
