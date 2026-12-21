import { expect, it, vi } from 'vitest';
import { installTilesetBarrier } from '../src/tilesets';

function bitmap() {
  const listeners: Array<() => void> = [];
  return {
    texture: { valid: false },
    isReady() { return this.texture.valid; },
    addLoadListener: vi.fn((cb: () => void) => listeners.push(cb)),
    decode() { this.texture = { valid: true }; listeners.splice(0).forEach(fn => fn()); },
  };
}
function fixture() {
  class Tiles {
    bitmaps = [bitmap()];
    atlas = [{ valid: true }];
    _destroyed = false;
    _needsRepaint = false;
    binds = 0;
    refreshTileset() { this.binds++; this.atlas = this.bitmaps.map(b => b.texture); }
  }
  class Scene {
    _spriteset = { _tilemap: new Tiles() };
    isReady() { return true; }
  }
  installTilesetBarrier({ ShaderTilemap: Tiles, Scene_Map: Scene });
  const scene = new Scene();
  return { scene, tiles: scene._spriteset._tilemap };
}

it('holds the previous atlas until every distinct replacement has decoded', () => {
  const { scene, tiles } = fixture();
  const [a] = tiles.bitmaps, b = bitmap(), previous = tiles.atlas;
  tiles.bitmaps.push(b, a);
  tiles.refreshTileset(); tiles.refreshTileset();
  expect(a.addLoadListener).toHaveBeenCalledOnce();
  b.decode();
  expect(tiles.atlas).toBe(previous);
  expect(scene.isReady()).toBe(false);
  a.decode();
  expect(scene.isReady()).toBe(true);
  expect(tiles.atlas).toEqual([a.texture, b.texture, a.texture]);
  expect(tiles.binds).toBe(1);
  expect(tiles._needsRepaint).toBe(true);
});

it('ignores late completion after in-place map switches or disposal', () => {
  const { tiles } = fixture();
  const [old] = tiles.bitmaps;
  tiles.refreshTileset();
  const current = tiles.bitmaps[0] = bitmap();
  tiles.refreshTileset();
  current.decode(); old.decode();
  expect(tiles.atlas[0]).toBe(current.texture);
  expect(tiles.binds).toBe(1);
  const last = tiles.bitmaps[0] = bitmap();
  tiles.refreshTileset();
  tiles._destroyed = true;
  last.decode();
  expect(tiles.binds).toBe(1);
});

it('preserves the synchronous path for already loaded tiles', () => {
  const { tiles, scene } = fixture();
  tiles.bitmaps[0].decode();
  tiles.refreshTileset();
  expect(tiles.binds).toBe(1);
  expect(scene.isReady()).toBe(true);
});
