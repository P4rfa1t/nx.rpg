// MV creates many system bitmaps just to warm the cache. Keep the original
// bitmap identity, URL mapping and hue listener, but delay unused requests.
export function installResources(g: any, mv: boolean) {
  const stats = { freshCanvas: 0, deferred: 0, demanded: 0, menuMs: 0, menuCount: 0, menuRepeatTotal: 0, menuFirst: 0, menuMax: 0, menuFirstHeap: 0, menuLastHeap: 0, backs: 0, retries: 0, recovered: 0, failed: 0 };
  const menu = g.Scene_Menu?.prototype;
  const manager = g.ImageManager;
  const bitmap = g.Bitmap?.prototype;
  let creating = false;
  if (menu?.create) {
    const create = menu.create, start = menu.start;
    const began = new WeakMap<object, number>();
    menu.create = function (...args: any[]) {
      began.set(this, Date.now());
      const previous = creating;
      creating = true;
      try { return create.apply(this, args); } finally { creating = previous; }
    };
    if (start) menu.start = function (...args: any[]) {
      const result = start.apply(this, args);
      if (began.has(this)) {
        stats.menuMs = Date.now() - began.get(this)!;
        stats.menuMax = Math.max(stats.menuMax, stats.menuMs);
        if (stats.menuCount) stats.menuRepeatTotal += stats.menuMs;
        stats.menuCount++;
        try { stats.menuLastHeap = Math.round(g.Switch?.memoryUsage?.()?.nativeHeapUsed / 1048576) || 0; }
        catch { stats.menuLastHeap = 0; }
        if (stats.menuCount === 1) {
          stats.menuFirst = stats.menuMs;
          stats.menuFirstHeap = stats.menuLastHeap;
        }
      }
      began.delete(this);
      return result;
    };
  }
  if (mv && menu?.create && manager?.loadSystem && bitmap?._requestImage &&
      bitmap.decode && bitmap.addLoadListener && bitmap.isRequestOnly && g.Bitmap.request) {
    const load = manager.loadSystem;
    const request = bitmap._requestImage, listen = bitmap.addLoadListener;
    const decode = bitmap.decode, ready = bitmap.isReady, only = bitmap.isRequestOnly;
    const pending = new WeakSet<object>();
    let warming = false, pruning = false;
    const cache = g.ImageCache?.prototype;
    const prune = cache?._truncateCache;
    if (prune) cache._truncateCache = function (...args: any[]) {
      const previous = pruning;
      pruning = true;
      try { return prune.apply(this, args); } finally { pruning = previous; }
    };
    manager.loadSystem = function (...args: any[]) {
      const previous = warming;
      warming = creating;
      try { return load.apply(this, args); } finally { warming = previous; }
    };
    bitmap._requestImage = function (url: string, ...args: any[]) {
      if (warming && this._decodeAfterRequest && !this._image && this._loadingState === 'none') {
        this._url = url;
        this._loadingState = 'pending';
        this._decodeAfterRequest = false;
        pending.add(this);
        stats.deferred++;
        return;
      }
      return request.call(this, url, ...args);
    };
    function demand(b: any) {
      if (!warming && !pruning && pending.delete(b)) {
        stats.demanded++;
        decode.call(b);
      }
    }
    bitmap.isRequestOnly = function () { return pending.has(this) || only.call(this); };
    bitmap.decode = function (...args: any[]) {
      if (pending.has(this)) return demand(this);
      return decode.apply(this, args);
    };
    bitmap.addLoadListener = function (...args: any[]) {
      demand(this);
      return listen.apply(this, args);
    };
    bitmap.isReady = function () {
      demand(this);
      return ready.call(this);
    };
    // A plugin can blit directly without a sprite or a load listener.
    for (const key of ['blt', 'bltImage']) {
      const draw = bitmap[key];
      if (draw) bitmap[key] = function (source: any, ...args: any[]) {
        demand(source);
        return draw.call(this, source, ...args);
      };
    }
  }

  // Size MV's canvas before getContext materializes the native raster.
  const make = bitmap?._createCanvas;
  if (mv && make && Function.prototype.toString.call(make).replace(/\s/g, '').includes(
    "this.__canvas=this.__canvas||document.createElement('canvas');this.__context=this.__canvas.getContext('2d');")) {
    // Skip redundant resets only on a brand-new stock MV bitmap. Resizing
    // an existing canvas must always reset its pixels and state.
    const stockCreate = Function.prototype.toString.call(make).replace(/\s/g, '') ===
      "function(width,height){this.__canvas=this.__canvas||document.createElement('canvas');this.__context=this.__canvas.getContext('2d');this.__canvas.width=Math.max(width||0,1);this.__canvas.height=Math.max(height||0,1);if(this._image){varw=Math.max(this._image.width||0,1);varh=Math.max(this._image.height||0,1);this.__canvas.width=w;this.__canvas.height=h;this._createBaseTexture(this._canvas);this.__context.drawImage(this._image,0,0);}this._setDirty();}";
    bitmap._createCanvas = function (width: number, height: number) {
      if (!this.__canvas) {
        const canvas = g.document.createElement('canvas');
        canvas.width = Math.max((this._image ? this._image.width : width) || 0, 1);
        canvas.height = Math.max((this._image ? this._image.height : height) || 0, 1);
        this.__canvas = canvas;
        if (stockCreate) {
          this.__context = canvas.getContext('2d');
          if (this._image) {
            this._createBaseTexture(this._canvas);
            this.__context.drawImage(this._image, 0, 0);
          }
          this._setDirty();
          stats.freshCanvas++;
          return;
        }
      }
      return make.apply(this, arguments);
    };
  }

  // MV's stock scroll-text window is screen-sized and transparent. Build its
  // backing only if a plugin actually makes the background visible.
  const scroll = g.Window_ScrollText?.prototype;
  if (mv && scroll?._refreshBack && scroll.updateTransform && scroll._refreshBack === g.Window?.prototype?._refreshBack) {
    const refresh = scroll._refreshBack, transform = scroll.updateTransform;
    const dirty = new WeakSet<object>();
    scroll._refreshBack = function () { dirty.add(this); stats.backs++; };
    scroll.updateTransform = function (...args: any[]) {
      if (this.visible && this.opacity > 0 && this.backOpacity > 0 && dirty.delete(this)) refresh.call(this);
      return transform.apply(this, args);
    };
  }
  const audio = g.WebAudio?.prototype;
  if (audio?._removeNodes) {
    const remove = audio._removeNodes;
    audio._removeNodes = function (...args: any[]) {
      const nodes = [this._sourceNode, this._gainNode, this._pannerNode];
      const result = remove.apply(this, args);
      for (const node of nodes) if (node && node !== this._sourceNode && node !== this._gainNode && node !== this._pannerNode) {
        try { node.disconnect?.(); } catch { /* already detached */ }
      }
      return result;
    };
  }
  // MV uses only the success callback. Observe the promise of this one
  // synchronous decode submission without changing how other callers decode.
  if (mv && audio?._onXhrLoad && audio._load) {
    const xhrLoad = audio._onXhrLoad;
    const retried = new WeakSet<object>();
    audio._onXhrLoad = function (...args: any[]) {
      const ctx = g.WebAudio._context, owner = this, am = g.AudioManager;
      if (!ctx?.decodeAudioData || am?._bgmBuffer !== owner) return xhrLoad.apply(owner, args);
      const original = ctx.decodeAudioData, url = owner._url;
      const own = Object.getOwnPropertyDescriptor(ctx, 'decodeAudioData');
      const current = () => am._bgmBuffer === owner && owner._url === url && am._currentBgm && !am._meBuffer;
      ctx.decodeAudioData = function (...params: any[]) {
        const job = original.apply(this, params);
        if (typeof params[1] === 'function' && !params[2]) job?.then?.(() => {
          if (retried.has(owner) && current() && owner._sourceNode) stats.recovered++;
        }, (error: any) => {
          if (error?.name !== 'EncodingError') throw error;
          stats.failed++;
          if (!current() || !owner._autoPlay || owner._sourceNode) return;
          if (retried.has(owner)) { owner._hasError = true; return; }
          retried.add(owner);
          stats.retries++;
          owner._load(url);
        });
        return job;
      };
      try { return xhrLoad.apply(owner, args); } finally {
        if (own) Object.defineProperty(ctx, 'decodeAudioData', own);
        else delete ctx.decodeAudioData;
      }
    };
  }
  return stats;
}
