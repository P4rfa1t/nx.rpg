import { expect, it } from 'vitest';
import { WindowSkins } from '../src/perf/window-skins';

it('merges map construction resizes and invalidates private templates on skin writes', () => {
  let paints = 0, resets = 0;
  class Canvas {
    dirty = false;
    constructor(private w: number, public height: number) {}
    get width() { return this.w; }
    set width(w: number) { this.w = w; this.dirty = false; resets++; }
  }
  class Bitmap {
    __canvas: Canvas;
    constructor(public width: number, public height: number) { this.__canvas = new Canvas(width, height); }
    blt(_src: unknown) { expect(this.__canvas.dirty).toBe(false); this.__canvas.dirty = true; }
  }
  class Sprite {
    value?: Bitmap;
    get bitmap() { return this.value; }
    set bitmap(v) { this.value = v; }
    setFrame() {}
    move() {}
  }
  const skin = { __canvas: { resizeSerial: 0 }, __context: { fillRect() {} }, isReady: () => true };
  class Base {
    _windowBackSprite = new Sprite(); _windowskin = skin; _margin = 2; _width = 100; _height = 80;
    _colorTone = [0, 0, 0]; visible = false; openness = 255; opacity = 255; backOpacity = 255;
    initialize() { this._refreshBack(); }
    _refreshBack() {}
    updateTransform() {}
  }
  Base.prototype._refreshBack = function() {
    var w = this._width - 4, h = this._height - 4;
    var bitmap = new Bitmap(w, h);
    this._windowBackSprite.bitmap = bitmap;
    bitmap.blt(this._windowskin);
    paints++;
  };
  let tone = 0, size = 100, emptyFirst = false;
  class Scene {
    createAllWindows() {
      const b = new Base();
      if (emptyFirst) { b._width = b._height = 0; b._refreshBack(); }
      b._width = size; b._height = size + 4; b._colorTone[0] = tone; b.initialize();
      for (let i = 0; i < 4; i++) { b._width++; b._refreshBack(); }
      return b;
    }
  }
  const scene = new Scene(), stats = new WindowSkins();
  const make = () => { const b = scene.createAllWindows(); b.visible = true; b.updateTransform(); return b._windowBackSprite.bitmap; };
  make(); expect(paints).toBe(5);
  stats.install({ Scene_Map: Scene, SceneManager: { _scene: scene }, Bitmap, Sprite, Window: Base, Window_Base: Base });
  emptyFirst = true;
  const hidden = scene.createAllWindows(); hidden.updateTransform();
  expect(stats.emptyDeferred).toBe(1);
  emptyFirst = false;
  expect(paints).toBe(5);
  expect(hidden._windowBackSprite.bitmap?.width).toBe(100);
  const a = make(), b = make();
  expect(a).not.toBe(b);
  expect(paints).toBe(7);
  expect(stats.skinHits).toBe(1);
  expect(stats.mapMerged - stats.emptyDeferred).toBe(12);
  skin.__context.fillRect(); make(); expect(paints).toBe(8);
  stats.pressure(true); make(); expect(paints).toBe(9);
  expect(stats.mapBuilds).toBe(5);
  expect(stats.templateBytes).toBe(0);
  stats.pressure(false);
  size = 512;
  for (let i = 0; i < 100; i++) {
    tone = i % 10;
    make(); make();
    expect(stats.templateBytes).toBeLessThanOrEqual(4 * 1024 * 1024);
  }
  expect(stats.peakTemplateBytes).toBe(4 * 1024 * 1024);
  expect(resets).toBe(96);
  expect(stats.recycled).toBe(resets);
  expect(a?.__canvas.dirty).toBe(true);
});

it('materializes empty cursors only for readers and restores nonempty selections', () => {
  let allocations = 0;
  class Bitmap { constructor(public w: number, public h: number) { allocations++; } }
  class Sprite {
    _bitmap?: Bitmap;
    get bitmap() { return this._bitmap; }
    set bitmap(v) { this._bitmap = v; }
    setFrame() {} move() {}
  }
  class Base {
    _padding = 2; _cursorRect = {x:0,y:0,width:0,height:0}; origin = {x:0,y:0};
    _windowCursorSprite = new Sprite(); _windowskin = true;
    updateTransform() {} initialize() { this._refreshCursor(); this._refreshCursor(); }
    _refreshCursor() {}
  }
  Base.prototype._refreshCursor = function() {
    var pad = this._padding;
    var w = this._cursorRect.width, h = this._cursorRect.height, w2 = w, h2 = h;
    var bitmap = new Bitmap(w2, h2);
    this._windowCursorSprite.bitmap = bitmap;
    if (w > 0 && h > 0 && this._windowskin) this._padding = pad;
  };
  class Scene {}
  const stats = new WindowSkins();
  stats.install({Window:Base,Window_Base:Base,Scene_Map:Scene,SceneManager:{_scene:new Scene()},Sprite});
  const a = new Base(), b = new Base(); a.initialize(); b.initialize();
  expect(allocations).toBe(0);
  expect(a._windowCursorSprite.bitmap?.w).toBe(0);
  b._cursorRect.width = 30; b._cursorRect.height = 20; b._refreshCursor();
  expect(b._windowCursorSprite.bitmap?.w).toBe(30);
  expect(allocations).toBe(2);
});
