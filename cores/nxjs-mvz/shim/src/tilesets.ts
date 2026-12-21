// MV's ShaderTilemap snapshots Bitmap._baseTexture, which can be replaced
// during decode. pixi-tilemap skips the entire layer if even one slot is invalid.
// Keep the current atlas until a complete replacement can be bound in one pass.
export function installTilesetBarrier(runtime: any): void {
  const proto = runtime.ShaderTilemap?.prototype;
  const descriptor = proto && Object.getOwnPropertyDescriptor(proto, 'refreshTileset');
  if (!descriptor?.writable || typeof descriptor.value !== 'function') return;
  const refresh = descriptor.value;
  const pending = new WeakMap<object, any[]>();
  const same = (a: any[], b: any[]) => a.length === b?.length && a.every((item, i) => item === b[i]);

  proto.refreshTileset = function (this: any, ...args: any[]) {
    const slots = this.bitmaps;
    const previous = pending.get(this);
    if (previous && same(previous, slots)) return;
    pending.delete(this);
    if (!Array.isArray(slots)) return refresh.apply(this, args);
    const waiting = new Set(slots.filter(b => typeof b?.isReady === 'function' &&
      typeof b.addLoadListener === 'function' && !b.isReady()));
    if (!waiting.size) return refresh.apply(this, args);

    // MV replaces individual slots in place when switching tilesets.
    const snapshot = slots.slice();
    pending.set(this, snapshot);
    for (const bitmap of waiting) {
      bitmap.addLoadListener(() => {
        if (!waiting.delete(bitmap) || waiting.size || pending.get(this) !== snapshot) return;
        pending.delete(this);
        if (this._destroyed || this.destroyed || !same(snapshot, this.bitmaps)) return;
        refresh.apply(this, args);
        this._needsRepaint = true;
      });
    }
  };

  // Also cover plugins that evict pending bitmaps from ImageManager's cache:
  // do not reveal map characters over an uninitialized atlas on scene entry.
  const map = runtime.Scene_Map?.prototype;
  const ready = map && Object.getOwnPropertyDescriptor(map, 'isReady');
  if (ready?.writable && typeof ready.value === 'function') {
    map.isReady = function (this: any) {
      return ready.value.apply(this, arguments) && !pending.has(this._spriteset?._tilemap);
    };
  }
}
