// MV allocates full-size decorations even for closed map windows. Defer only
// stock decorations during construction. Contents and event logic stay eager.
export class WindowSkins {
  deferred = 0;
  painted = 0;
  merged = 0;
  paletteHits = 0;
  reusedContents = 0;
  skinHits = 0;
  private templates = new Map<string, any>();
  private pause = false;
  pressure(high: boolean) {
    this.pause = high;
    if (high) this.templates.clear();
  }

  install(g: any) {
    const w = g.Window?.prototype, base = g.Window_Base?.prototype;
    const bitmap = Object.getOwnPropertyDescriptor(g.Sprite?.prototype ?? {}, 'bitmap');
    if (!w?.updateTransform || !base?.initialize || !bitmap?.get || !bitmap.set || !g.Scene_Map) return;
    const init = base.initialize, transform = w.updateTransform;
    const isMenu = () => g.Scene_MenuBase && g.SceneManager?._scene instanceof g.Scene_MenuBase;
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
        palette.clear(); templates.clear(); admitted.clear();
        lastSkin = new WeakRef(source); lastRevision = revision;
      }
      return true;
    }
    const colors = base.textColor;
    if (typeof colors === 'function' && /return this.windowskin.getPixel/.test(String(colors))) {
      base.textColor = function (n: number) {
        const skin = this.windowskin;
        if (!isMenu() || !syncSkin(skin) || !Number.isInteger(n) || n < 0 || n >= 32) {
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
      cmd.initialize = function () {
        if (!isMenu()) return initialize.apply(this, arguments);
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
        const result = create.apply(this, arguments);
        if (fresh.has(this)) fresh.set(this, this.contents);
        return result;
      };
    }
    const constructing = new WeakSet<object>();
    const pending = new WeakMap<object, () => void>();
    const stats = this;
    base.initialize = function () {
      if (!(g.SceneManager?._scene instanceof g.Scene_Map) && !isMenu()) return init.apply(this, arguments);
      constructing.add(this);
      try { return init.apply(this, arguments); } finally { constructing.delete(this); }
    };
    for (const [key, field] of [['_refreshBack', '_windowBackSprite'], ['_refreshFrame', '_windowFrameSprite']]) {
      const refresh = w[key];
      if (typeof refresh !== 'function') continue;
      const text = Function.prototype.toString.call(refresh).replace(/\s/g, '');
      if (!text.includes(`this.${field}.bitmap=bitmap;`) || !text.includes('varbitmap=newBitmap(w,h);') ||
          !text.includes('bitmap.blt(') || !text.startsWith('function(){var')) continue;
      w[key] = function () {
        const sprite = this[field];
        if (sprite && pending.has(sprite)) {
          pending.delete(sprite);
          delete sprite.bitmap;
          stats.merged++;
        }
        if (!constructing.has(this) || !sprite || this[key] !== w[key] || !this._windowskin?.isReady?.() ||
            this._width <= 0 || this._height <= 0 || Object.hasOwn(sprite, 'bitmap') ||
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
          if (stats.pause || !isMenu() || !syncSkin(skin) || width <= 0 || height <= 0 || width * height > 262144) {
            refresh.call(this);
          } else {
            const id = [key, width, height, margin, ...this._colorTone].join('/');
            const template = templates.get(id);
            if (template) {
              const copy = new g.Bitmap(width, height);
              copy.blt(template, 0, 0, width, height, 0, 0);
              sprite.bitmap = copy;
              sprite.setFrame(0, 0, width, height);
              if (margin || key === '_refreshBack') sprite.move(margin, margin);
              stats.skinHits++;
            } else {
              refresh.call(this);
              if (sprite.bitmap && admitted.has(id)) {
                if (templates.size >= 8) templates.delete(templates.keys().next().value!);
                const saved = new g.Bitmap(width, height);
                saved.blt(sprite.bitmap, 0, 0, width, height, 0, 0);
                templates.set(id, saved);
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
