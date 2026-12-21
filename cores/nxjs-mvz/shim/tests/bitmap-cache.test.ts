import { expect, it, vi } from 'vitest';
import { BitmapReuse } from '../src/bitmap-cache';

function fixture() {
  class Bitmap {
    _image = { nativeImg: {}, width: 1024, height: 1024, complete: true };
    __baseTexture = { source: this._image, _glTextures: { 3: {} }, hasLoaded: true, _destroyed: false, destroy: vi.fn() };
    _loadingState = 'loaded';
    __canvas: any;
    _requestImage(_url: string) {}
  }
  class ImageCache {
    _items: Record<string, any> = {};
    add(key: string, bitmap: Bitmap) { this._items[key] = { key, bitmap }; }
    get(key: string) { return this._items[key]?.bitmap; }
    _truncateCache() { for (const [k,v] of Object.entries(this._items)) if (!v.reservationId) delete this._items[k]; }
  }
  const cache = new ImageCache();
  const manager = { _imageCache: cache, clear() { this._imageCache = new ImageCache(); }, _generateCacheKey() {} };
  const reuse = new BitmapReuse();
  const textureGC = { count: 1000, maxIdle: 300 };
  reuse.install({ Bitmap, ImageCache, ImageManager: manager, Graphics: { _renderer: { CONTEXT_UID: 3, textureGC } } });
  return { cache, manager, reuse, Bitmap, textureGC };
}

it('returns the same bitmap and resident texture for an exact key only', () => {
  const { cache, Bitmap, reuse, manager } = fixture();
  const b = new Bitmap();
  cache.add('img/絵.png:0', b);
  cache._truncateCache();
  expect(cache.get('img/絵.png:90')).toBeUndefined();
  expect(cache.get('img/絵.png:0')).toBe(b);
  expect([reuse.reused, reuse.resident, reuse.bytes]).toEqual([1, 1, 0]);
  cache._truncateCache(); manager.clear();
  expect(manager._imageCache.get('img/絵.png:0')).toBeUndefined();
  expect(reuse.bytes).toBe(0);
});

it('does not retain canvases or revive destroyed, replaced or pending sources', () => {
  const { cache, Bitmap, reuse } = fixture();
  const list = Array.from({ length: 5 }, () => new Bitmap());
  list[0].__canvas = {}; list[1]._loadingState = 'pending';
  list.forEach((b, i) => cache.add('img/' + i, b));
  cache._items['img/4'].reservationId = 12;
  cache._truncateCache();
  list[2].__baseTexture._destroyed = true;
  list[3]._image.nativeImg = {};
  for (let i = 0; i < 4; i++) expect(cache.get('img/' + i)).toBeUndefined();
  expect(cache.get('img/4')).toBe(list[4]);
  expect(reuse.bytes).toBe(0);
});

it('shrinks under pressure without destroying a sprite’s live texture', () => {
  const { cache, Bitmap, reuse } = fixture();
  const live = new Bitmap();
  cache.add('img/live', live);
  for (let i = 0; i < 9; i++) cache.add('img/' + i, new Bitmap());
  cache._truncateCache();
  expect(reuse.bytes).toBe(24 * 1048576);
  reuse.pressure(0.65, 0); expect(reuse.bytes).toBe(8 * 1048576);
  reuse.pressure(0.81, 0); expect(reuse.bytes).toBe(0);
  expect(reuse.evicted).toBe(10);
  expect(live.__baseTexture.destroy).not.toHaveBeenCalled();
});

it('counts decoded files separately from coalesced waiters', () => {
  const { Bitmap, reuse } = fixture();
  for (const shared of [false, true, false]) {
    const b = new Bitmap(); b._requestImage('img/a.png'); reuse.ready(b._image, shared);
  }
  expect([reuse.decoded, reuse.repeats]).toEqual([2, 1]);
});

it('limits texture grace to a bounded transition and stops protecting at pressure', () => {
  const { cache, Bitmap, reuse, textureGC } = fixture();
  const images = Array.from({ length: 4 }, () => new Bitmap());
  const textures = images.map(b => Object.assign(b.__baseTexture, { touched: 700 }));
  images.forEach((b,i) => cache.add('img/' + i, b));
  cache._truncateCache();
  reuse.pressure(0.4, 0.1);
  expect(textures.map(t => t.touched)).toEqual([700, 880, 880, 880]);
  textureGC.count = 1200;
  reuse.pressure(0.4, 0.1);
  expect(reuse.protectedTextures).toBe(3);
  reuse.pressure(0.9, 0.1);
  expect(reuse.bytes).toBe(0);
});

it('reuses still-live evicted portraits without reviving stale native images', () => {
  const { cache, Bitmap, reuse, manager } = fixture();
  const list = Array.from({ length: 10 }, () => new Bitmap());
  list.forEach((b,i) => cache.add('img/pictures/' + i, b));
  cache._truncateCache();
  list[0]._image.nativeImg = {};
  expect(cache.get('img/pictures/0')).toBeUndefined();
  expect(cache.get('img/pictures/1')).toBe(list[1]);
  expect(reuse.weakHits).toBe(1);
  manager.clear();
  expect(manager._imageCache.get('img/pictures/2')).toBeUndefined();
});

it('retires expired references incrementally and drops the pool at high image pressure', () => {
  vi.useFakeTimers();
  try {
    const { cache, Bitmap, reuse } = fixture();
    const list = Array.from({ length: 5 }, () => new Bitmap());
    list.forEach((b,i) => cache.add('img/' + i, b));
    cache._truncateCache();
    vi.advanceTimersByTime(16000);
    reuse.pressure(0.3, 0.1);
    expect(reuse.expired).toBe(3);
    expect(reuse.bytes).toBe(8 * 1048576);
    reuse.pressure(0.3, 0.1, 0, 339);
    expect(reuse.bytes).toBe(0);
    expect(reuse.droppedBytes).toBe(20 * 1048576);
    for (const b of list) expect(b.__baseTexture.destroy).not.toHaveBeenCalled();
  } finally { vi.useRealTimers(); }
});

it('scales the secondary pool with total pixel memory without pinning live portraits', () => {
  const { cache, Bitmap, reuse } = fixture();
  const pictures = Array.from({ length: 6 }, () => new Bitmap());
  pictures.forEach((b,i) => cache.add('img/pictures/' + i, b));
  cache._truncateCache();
  reuse.pressure(0.34, 0.16, 49, 123, 48);
  expect(reuse.bytes).toBe(12 * 1048576);
  reuse.pressure(0.34, 0.16, 49, 123, 80);
  expect(reuse.bytes).toBe(8 * 1048576);
  reuse.pressure(0.34, 0.16, 49, 250, 80);
  expect(reuse.bytes).toBe(0);
  cache.add('img/pictures/live', pictures[0]); cache._truncateCache();
  expect(cache.get('img/pictures/live')).toBe(pictures[0]);
  expect(reuse.bytes).toBe(0);
  reuse.pressure(0.3, 0.1);
  expect(reuse.budgetBytes).toBe(24 * 1048576);
});
