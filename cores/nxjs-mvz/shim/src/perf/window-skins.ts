// MV allocates full-size decorations even for closed map windows. Defer only
// stock decorations during construction. Contents and event logic stay eager.
export class WindowSkins {
  deferred = 0;
  painted = 0;
  merged = 0;
  paletteHits = 0;
  reusedContents = 0;
  skinHits = 0;
  templateBytes = 0;
  peakTemplateBytes = 0;
  recycled = 0;
  private clearTemplates() {
    this.templates.clear();
    this.templateBytes = 0;
  }
  mapBuilds = 0;
  mapBuildMaxMs = 0;
  mapMerged = 0;
  cursorDeferred = 0;
  emptyDeferred = 0;
  private templates = new Map<string, any>();
  private pause = false;
  pressure(high: boolean) {
    this.pause = high;
    if (high) this.clearTemplates();
  }

  install(g: any) {
    const w = g.Window?.prototype, base = g.Window_Base?.prototype;
    const bitmap = Object.getOwnPropertyDescriptor(g.Sprite?.prototype ?? {}, 'bitmap');
    if (!w?.updateTransform || !base?.initialize || !bitmap?.get || !bitmap.set || !g.Scene_Map) return;
    const init = base.initialize, transform = w.updateTransform;
    const isMenu = () => g.Scene_MenuBase && g.SceneManager?._scene instanceof g.Scene_MenuBase;
    const isMap = () => g.SceneManager?._scene instanceof g.Scene_Map;
    let buildingMap = 0;
    const map = g.Scene_Map.prototype, build = map.createAllWindows;
    const stats = this;
    // Subclasses often resize again after Window_Base.initialize returns.
    // Keep decorations lazy until read or displayed, including those resizes.
    if (typeof build === 'function') map.createAllWindows = function () {
      const start = performance.now();
      buildingMap++;
      try { return build.apply(this, arguments); } finally {
        buildingMap--;
        stats.mapBuilds++;
        stats.mapBuildMaxMs = Math.max(stats.mapBuildMaxMs, performance.now() - start);
      }
    };
    // Keep only private render templates, never window objects or handlers.
    // Track writes to an already materialized skin independently of its URL.
    const templates = this.templates;
    let lastSkin: WeakRef<object> | undefined, lastRevision = -1;
    const palette = new Map<number, string>();
    const revisions = new WeakMap<object, { writes: number }>();
    const admitted = new Set<string>();
    function syncSkin(skin: any) {
      const canvas = skin?.__canvas;
      const source = canvas || skin?._image?.nativeImg;
      if (!source || !skin.isReady()) return false;
      let revision = 0;
      if (canvas) {
        if (!Number.isFinite(canvas.resizeSerial)) return false;
        let version = revisions.get(canvas);
        if (!version) {
          const ctx = skin.__context;
          if (!ctx || !Object.isExtensible(ctx)) return false;
          const counter = { writes: 0 };
          for (const key of ['clearRect', 'drawImage', 'fill', 'fillRect', 'fillText', 'putImageData', 'stroke', 'strokeRect', 'strokeText', 'reset']) {
            const draw = ctx[key];
            if (typeof draw !== 'function') continue;
            ctx[key] = function () { counter.writes++; return draw.apply(this, arguments); };
          }
          version = counter;
          revisions.set(canvas, version);
        }
        revision = canvas.resizeSerial + version.writes;
      }
      if (lastSkin?.deref() !== source || lastRevision !== revision) {
        palette.clear(); stats.clearTemplates(); admitted.clear();
        lastSkin = new WeakRef(source); lastRevision = revision;
      }
      return true;
    }
    const colors = base.textColor;
    if (typeof colors === 'function' && /return this.windowskin.getPixel/.test(String(colors))) {
      base.textColor = function (n: number) {
        const skin = this.windowskin;
        if ((!isMenu() && !isMap()) || !syncSkin(skin) || !Number.isInteger(n) || n < 0 || n >= 32) {
          return colors.apply(this, arguments);
        }
        if (palette.has(n)) { stats.paletteHits++; return palette.get(n); }
        const color = colors.apply(this, arguments);
        if (!syncSkin(skin)) return color;
        palette.set(n, color);
        return color;
      };
    }
    // Stock command windows allocate a blank contents bitmap twice during
    // construction. Reuse only that first blank buffer, never a live menu.
    const cmd = g.Window_Command?.prototype;
    const stock = (fn: any) => typeof fn === 'function' ? Function.prototype.toString.call(fn).replace(/\s/g, '') : '';
    if (cmd && stock(cmd.refresh) === 'function(){this.clearCommandList();this.makeCommandList();this.createContents();Window_Selectable.prototype.refresh.call(this);}' &&
        stock(cmd.createContents) === 'function(){this.contents=newBitmap(this.contentsWidth(),this.contentsHeight());this.resetFontSettings();}') {
      const initialize = cmd.initialize, create = cmd.createContents;
      const fresh = new WeakMap<object, any>();
      const owned = new WeakMap<object, any>();
      cmd.initialize = function () {
        if (!isMenu() && !(buildingMap && isMap())) return initialize.apply(this, arguments);
        fresh.set(this, null);
        try { return initialize.apply(this, arguments); } finally { fresh.delete(this); }
      };
      cmd.createContents = function () {
        const prior = fresh.get(this);
        if (prior && this.contents === prior && prior.width === this.contentsWidth() && prior.height === this.contentsHeight()) {
          fresh.delete(this);
          stats.reusedContents++;
          return this.resetFontSettings();
        }
        // PIXI 4 keeps uploaded base textures alive for hundreds of frames.
        // Evict only our superseded window's GPU copy. Never close a bitmap
        // or mutate its pixels: plugins may still render the previous one.
        const menu = g.__nxJscRuntime === true && g.Window_MenuCommand &&
          Object.getPrototypeOf(this) === g.Window_MenuCommand.prototype && isMenu();
        const previous = menu ? owned.get(this) : undefined;
        const old = previous && previous === this.contents ? previous : undefined;
        const source = menu ? g.__nxCanvasSource : undefined;
        if (menu) g.__nxCanvasSource = 'MenuCommand';
        let result;
        try { result = create.apply(this, arguments); }
        finally { if (menu) g.__nxCanvasSource = source; }
        if (menu) {
          const next = this.contents;
          owned.set(this, next);
          const texture = old?.__baseTexture, renderer = g.Graphics?._renderer;
          const tm = renderer?.textureManager;
          if (old && old !== next && !old._image && !old.cacheEntry && texture &&
              texture !== next?.__baseTexture && texture.source === old.__canvas &&
              texture._glTextures?.[renderer?.CONTEXT_UID] && tm?.renderer === renderer &&
              typeof tm.destroyTexture === 'function' && Array.isArray(tm._managedTextures) &&
              tm._managedTextures.includes(texture)) tm.destroyTexture(texture);
        }
        if (fresh.has(this)) fresh.set(this, this.contents);
        return result;
      };
    }
    const constructing = new WeakSet<object>();
    const pending = new WeakMap<object, () => void>();
    base.initialize = function () {
      if (!isMap() && !isMenu()) return init.apply(this, arguments);
      constructing.add(this);
      try { return init.apply(this, arguments); } finally { constructing.delete(this); }
    };
    // Stock MV creates a new cursor bitmap even for an empty selection on
    // every resize. Preserve plugin reads while avoiding unused allocations.
    const cursor = w._refreshCursor;
    const cursorBody = stock(cursor);
    if (cursorBody.startsWith('function(){varpad=this._padding;') &&
        cursorBody.includes('varbitmap=newBitmap(w2,h2);this._windowCursorSprite.bitmap=bitmap;') &&
        cursorBody.includes('if(w>0&&h>0&&this._windowskin)')) {
      w._refreshCursor = function () {
        const sprite = this._windowCursorSprite;
        const empty = this._cursorRect?.width === 0 && this._cursorRect?.height === 0;
        if (sprite && pending.has(sprite)) {
          pending.delete(sprite);
          delete sprite.bitmap;
        }
        if (!empty || !(buildingMap || constructing.has(this)) || !sprite || sprite._bitmap ||
            Object.hasOwn(sprite, 'bitmap') || !Object.isExtensible(sprite) ||
            Object.getPrototypeOf(sprite) !== g.Sprite.prototype) return cursor.apply(this, arguments);
        sprite.setFrame(0, 0, 0, 0);
        sprite.move(Math.max(this._cursorRect.x + this._padding - this.origin.x, this._padding),
          Math.max(this._cursorRect.y + this._padding - this.origin.y, this._padding));
        const paint = () => {
          if (!pending.delete(sprite)) return;
          delete sprite.bitmap;
          if (!sprite._destroyed && this._windowCursorSprite === sprite) cursor.call(this);
        };
        Object.defineProperty(sprite, 'bitmap', {
          configurable: true,
          get() { paint(); return bitmap.get!.call(sprite); },
          set(value) { pending.delete(sprite); delete sprite.bitmap; bitmap.set!.call(sprite, value); },
        });
        pending.set(sprite, paint);
        stats.cursorDeferred++;
      };
    }
    for (const [key, field] of [['_refreshBack', '_windowBackSprite'], ['_refreshFrame', '_windowFrameSprite']]) {
      const refresh = w[key];
      if (typeof refresh !== 'function') continue;
      const text = Function.prototype.toString.call(refresh).replace(/\s/g, '');
      if (!text.includes(`this.${field}.bitmap=bitmap;`) || !text.includes('varbitmap=newBitmap(w,h);') ||
          !text.includes('bitmap.blt(') || !text.startsWith('function(){var')) continue;
      w[key] = function () {
        const sprite = this[field];
        // A cached windowskin can fire its load callback before move().
        // Its zero-size decorations are superseded by the first real layout.
        const empty = buildingMap && this._width === 0 && this._height === 0 && !sprite?._bitmap;
        if (sprite && pending.has(sprite)) {
          stats.merged++;
          if (buildingMap) stats.mapMerged++;
          // Pending paint reads the final geometry and tone on demand.
          if ((buildingMap || constructing.has(this)) && this._width > 0 && this._height > 0 && this._windowskin?.isReady?.()) return;
          pending.delete(sprite);
          delete sprite.bitmap;
        }
        if ((!constructing.has(this) && !(buildingMap && isMap())) || !sprite || this[key] !== w[key] || !this._windowskin?.isReady?.() ||
            (!empty && (this._width <= 0 || this._height <= 0)) || Object.hasOwn(sprite, 'bitmap') ||
            Object.getPrototypeOf(sprite) !== g.Sprite.prototype || !Object.isExtensible(sprite)) {
          return refresh.apply(this, arguments);
        }
        const paint = () => {
          if (!pending.delete(sprite)) return;
          delete sprite.bitmap;
          if (this[field] !== sprite || sprite._destroyed) return;
          const skin = this._windowskin;
          const margin = key === '_refreshBack' ? this._margin : 0;
          const width = this._width - margin * 2, height = this._height - margin * 2;
          if (stats.pause || (!isMenu() && !isMap()) || !syncSkin(skin) || width <= 0 || height <= 0 || width * height > 262144) {
            refresh.call(this);
          } else {
            const tone = key === '_refreshBack' ? this._colorTone.join('/') : '';
            const id = `${key}/${width}/${height}/${margin}/${tone}`;
            const template = templates.get(id);
            if (template) {
              const copy = new g.Bitmap(width, height);
              copy.blt(template.bitmap, 0, 0, width, height, 0, 0);
              sprite.bitmap = copy;
              sprite.setFrame(0, 0, width, height);
              if (margin || key === '_refreshBack') sprite.move(margin, margin);
              stats.skinHits++;
            } else {
              refresh.call(this);
              if (sprite.bitmap && syncSkin(skin) && admitted.has(id)) {
                // Only recycle our own private snapshots. A plugin may retain
                // the visible window bitmap after the scene has disappeared.
                const bytes = width * height * 4;
                let saved;
                while (templates.size && (templates.size >= 8 || stats.templateBytes + bytes > 4 * 1024 * 1024)) {
                  const oldest = templates.keys().next().value!;
                  const victim = templates.get(oldest);
                  templates.delete(oldest);
                  stats.templateBytes -= victim.bytes;
                  const canvas = victim.bitmap.__canvas;
                  if (!saved && canvas && canvas.width === width && canvas.height === height) {
                    // Same-size assignment resets pixels, clips, path and drawing state in nx.js.
                    canvas.width = width;
                    saved = victim.bitmap;
                    stats.recycled++;
                  }
                }
                saved ??= new g.Bitmap(width, height);
                saved.blt(sprite.bitmap, 0, 0, width, height, 0, 0);
                templates.set(id, { bitmap: saved, bytes });
                stats.templateBytes += bytes;
                stats.peakTemplateBytes = Math.max(stats.peakTemplateBytes, stats.templateBytes);
              } else {
                if (admitted.size >= 32) admitted.clear();
                admitted.add(id);
              }
            }
          }
          stats.painted++;
        };
        // Reading a decoration from a plugin is a demand, replacing it is a
        // cancellation. Remove the temporary accessor before invoking MV.
        Object.defineProperty(sprite, 'bitmap', {
          configurable: true,
          get() { paint(); return bitmap.get!.call(sprite); },
          set(value) {
            pending.delete(sprite);
            delete sprite.bitmap;
            bitmap.set!.call(sprite, value);
          },
        });
        pending.set(sprite, paint);
        stats.deferred++;
        if (empty) stats.emptyDeferred++;
      };
    }
    w.updateTransform = function () {
      if (this.visible && this.openness > 0 && this.opacity > 0) {
        if (this.backOpacity > 0) pending.get(this._windowBackSprite)?.();
        pending.get(this._windowFrameSprite)?.();
      }
      return transform.apply(this, arguments);
    };
  }
}
