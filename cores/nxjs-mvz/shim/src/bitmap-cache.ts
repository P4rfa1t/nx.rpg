// A small second chance for stock MV file bitmaps evicted by pixel count.
// The engine still owns reservations and the renderer owns GL lifetimes.
const MiB = 1048576;
export class BitmapReuse {
  onReady?: (b: any) => void;
  onClear?: () => void;
  hits = 0;
  portraitHits = 0;
  portraitMisses = 0;
  weakHits = 0;
  expired = 0;
  gpuDrops = 0;
  trackedTextures = 0;
  orphanMiB = 0;
  droppedBytes = 0;
  private owners = new WeakMap<object, WeakRef<object>>();
  // An evicted portrait can still be owned by another sprite. Keep identity
  // only, never force its decoded pixels to survive GC.
  private portraits = new Map<string, { ref: WeakRef<any>; native: WeakRef<object> }>();
  reused = 0;
  resident = 0;
  protectedTextures = 0;
  private runtime: any;
  private grace = new WeakMap<object, { gc: any; until: number }>();
  evicted = 0;
  decoded = 0;
  repeats = 0;
  bytes = 0;
  private budget = 24 * MiB;
  get budgetBytes() { return this.budget; }
  private pool = new Map<string, { bitmap: any; bytes: number; source: any; native: any; expires: number }>();
  private seen = new Set<string>();
  private keys = new WeakMap<object, string>();

  // Use the pre-blob URL for encrypted images. Coalesced waiters are not decodes.
  ready(image: object, shared: boolean) {
    const url = this.keys.get(image);
    if (!url || shared) return;
    this.decoded++;
    if (this.seen.delete(url)) this.repeats++;
    this.seen.add(url);
    if (this.seen.size > 512) this.seen.delete(this.seen.values().next().value!);
  }

  pressure(native: number, js: number, textureMiB = 0, imageMiB = 0, canvasMiB = 0) {
    const pixelsMiB = imageMiB + canvasMiB;
    this.budget = native >= 0.8 || js >= 0.85 || pixelsMiB >= 320 || textureMiB >= 256 ? 0 :
      native >= 0.6 || pixelsMiB >= 192 || textureMiB >= 128 ? 8 * MiB :
      pixelsMiB >= 128 || native >= 0.45 ? 12 * MiB : 24 * MiB;
    const now = Date.now();
    let retire = 3;
    for (const [key, entry] of this.pool) {
      if (entry.expires <= now && retire > 0) { this.drop(key); this.expired++; retire--; }
    }
    // Only retire the GL backing of idle, reloadable images whose Bitmap
    // owner is gone. Pixi keeps its source and can rebind it on demand.
    const r = this.runtime?.Graphics?._renderer;
    const tm = r?.textureManager, textures = tm?._managedTextures;
    this.trackedTextures = this.orphanMiB = 0;
    if ((pixelsMiB >= 128 || textureMiB >= 96 || native >= 0.6) && Array.isArray(textures) &&
        typeof tm.destroyTexture === 'function' && Number.isFinite(r.textureGC?.count)) {
      let remaining = pixelsMiB >= 320 ? 6 : 3;
      const idle = pixelsMiB >= 320 ? 60 : 180;
      for (let i = textures.length - 1; i >= 0; --i) {
        const t = textures[i];
        const owner = t && this.owners.get(t);
        if (!owner) continue;
        this.trackedTextures++;
        if (owner.deref()) continue;
        this.orphanMiB += (t.realWidth || t.width || 0) * (t.realHeight || t.height || 0) * 4 / MiB;
        if (!remaining || t._glRenderTargets || t._destroyed || !t.hasLoaded ||
            !t.source?.nativeImg || !t._glTextures?.[r.CONTEXT_UID] || !Number.isFinite(t.touched) ||
            r.textureGC.count - t.touched < idle || r.boundTextures?.includes(t)) continue;
        tm.destroyTexture(t, false);
        this.owners.delete(t);
        this.gpuDrops++; remaining--;
      }
    }
    this.trim();
    // A promoted image may have since acquired a writable canvas or a
    // replacement source. Release stale secondary references even on misses.
    for (const [key, item] of this.pool) {
      if (!this.valid(item.bitmap) || item.bitmap._image !== item.source ||
          item.source.nativeImg !== item.native) this.drop(key);
    }
    // Give recently evicted, already uploaded pictures one short transition
    // to be reused. Never upload speculatively or pin a render target.
    if (this.budget <= 8 * MiB || js >= 0.8) return;
    const renderer = this.runtime?.Graphics?._renderer;
    const gc = renderer?.textureGC;
    if (!gc || !Number.isFinite(gc.count) || !(gc.maxIdle > 0)) return;
    let left = 12 * MiB;
    for (const item of Array.from(this.pool.values()).reverse()) {
      const t = item.bitmap.__baseTexture;
      const lease = this.grace.get(item.bitmap);
      if (lease?.gc !== gc || !lease || gc.count >= lease.until || item.bytes > left ||
          !this.valid(item.bitmap) || !t._glTextures?.[renderer.CONTEXT_UID] || !Number.isFinite(t.touched)) continue;
      left -= item.bytes;
      const floor = Math.min(gc.count, lease.until - gc.maxIdle);
      if (t.touched < floor) { t.touched = floor; this.protectedTextures++; }
    }
  }

  private drop(key: string, reuse = false) {
    const item = this.pool.get(key);
    if (!item) return;
    this.pool.delete(key);
    this.bytes -= item.bytes;
    if (!reuse) { this.evicted++; this.droppedBytes += item.bytes; }
    // Never dispose shared bitmaps or GL objects on eviction. Live sprites
    // may still use them. Pixi's idle collector can release GPU storage.
  }

  private trim() {
    while (this.bytes > this.budget || this.pool.size > 48) this.drop(this.pool.keys().next().value!);
  }

  private valid(b: any) {
    const t = b?.__baseTexture;
    return b?._loadingState === 'loaded' && !b.__canvas && b._image?.complete &&
      b._image.nativeImg && t?.source === b._image && !t._destroyed && !t._glRenderTargets &&
      t.hasLoaded && !b._loadListeners?.length;
  }

  install(g: any) {
    const manager = g.ImageManager, cache = g.ImageCache?.prototype;
    const proto = g.Bitmap?.prototype;
    if (!manager?._imageCache?._items || !cache?._truncateCache || !cache.get || !cache.add ||
        !manager.clear || !proto?._requestImage || !manager._generateCacheKey) return;
    this.runtime = g;
    const self = this, original = proto._requestImage;
    proto._requestImage = function (url: string, ...args: any[]) {
      const result = original.call(this, url, ...args);
      if (this._image && typeof url === 'string' && url.length <= 1024 && /^img\//.test(url)) {
        self.keys.set(this._image, url);
      }
      return result;
    };
    // A bitmap can replace its texture after decode. Register the actual
    // owner at creation too, before load listeners can change the source.
    const create = proto._createBaseTexture;
    if (typeof create === 'function') proto._createBaseTexture = function (source: any) {
      const result = create.apply(this, arguments);
      if (source?.nativeImg && this.__baseTexture?.source === source) {
        self.owners.set(this.__baseTexture, new WeakRef(this));
      }
      return result;
    };
    const decode = proto.decode;
    if (typeof decode === 'function') proto.decode = function () {
      const pending = this._loadingState !== 'loaded';
      const result = decode.apply(this, arguments);
      if (pending && self.valid(this)) self.owners.set(this.__baseTexture, new WeakRef(this));
      if (pending && self.valid(this) && /^img\/(pictures|faces|characters|system)\//.test(this._url)) self.onReady?.(this);
      return result;
    };
    const clear = manager.clear, prune = cache._truncateCache, get = cache.get, add = cache.add;
    manager.clear = function (...args: any[]) {
      self.onClear?.();
      self.portraits.clear();
      for (const key of self.pool.keys()) self.drop(key);
      return clear.apply(this, args);
    };
    cache.add = function (key: string, ...args: any[]) {
      if (this === manager._imageCache) { self.drop(key); self.portraits.delete(key); }
      return add.call(this, key, ...args);
    };
    cache._truncateCache = function (...args: any[]) {
      if (this !== manager._imageCache) return prune.apply(this, args);
      const items = this._items;
      const before = Object.values<any>(items);
      const result = prune.apply(this, args);
      // A bulk eviction can exceed both caps. Admit the most recently
      // touched entries last, so they survive trimming even after a cache hit.
      const removed = before.filter(item => !items[item.key] && item.reservationId == null);
      removed.sort((a, b) => (a.touch || 0) - (b.touch || 0));
      for (const item of removed) {
        const key = item.key, b = item.bitmap;
        if (typeof key !== 'string' ||
            key.length > 1024 || !key.startsWith('img/') || !self.valid(b)) continue;
        if (key.startsWith('img/pictures/') && typeof b._image.nativeImg === 'object') {
          if (self.portraits.size >= 96) self.portraits.delete(self.portraits.keys().next().value!);
          self.portraits.set(key, { ref: new WeakRef(b), native: new WeakRef(b._image.nativeImg) });
        }
        const bytes = b._image.width * b._image.height * 4;
        if (!Number.isSafeInteger(bytes) || bytes <= 0 || bytes > self.budget) continue;
        self.drop(key);
        self.pool.set(key, { bitmap: b, bytes, source: b._image, native: b._image.nativeImg, expires: Date.now() + (key.startsWith('img/pictures/') ? 30000 : 15000) });
        const gc = g.Graphics?._renderer?.textureGC;
        if (gc && Number.isFinite(gc.count)) self.grace.set(b, { gc, until: gc.count + 180 });
        self.bytes += bytes;
        self.trim();
      }
      return result;
    };
    cache.get = function (key: string) {
      const b = get.call(this, key);
      if (this !== manager._imageCache) return b;
      const portrait = typeof key === 'string' && key.startsWith('img/pictures/');
      if (b) {
        if (portrait && self.valid(b)) self.portraitHits++;
        if (b._loadingState === 'loaded') self.hits++;
        return b;
      }
      const entry = self.pool.get(key);
      if (!entry) {
        if (!portrait) return b;
        const weak = self.portraits.get(key);
        const live = weak?.ref.deref();
        self.portraits.delete(key);
        if (!live || !self.valid(live) || weak?.native.deref() !== live._image.nativeImg) {
          self.portraitMisses++;
          return b;
        }
        self.weakHits++;
        self.portraitHits++;
        this.add(key, live);
        return live;
      }
      const saved = entry.bitmap;
      if (!self.valid(saved) || saved._image !== entry.source || saved._image.nativeImg !== entry.native) {
        self.drop(key);
        return b;
      }
      self.drop(key, true);
      self.reused++;
      if (portrait) self.portraitHits++;
      const renderer = g.Graphics?._renderer;
      if (saved.__baseTexture._glTextures?.[renderer?.CONTEXT_UID]) {
        self.resident++;
        const count = renderer?.textureGC?.count;
        if (Number.isFinite(count) && self.budget === 24 * MiB) saved.__baseTexture.touched = count;
      }
      this.add(key, saved);
      return saved;
    };
  }
}
