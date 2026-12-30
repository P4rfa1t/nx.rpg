// MV's ShaderTilemap snapshots Bitmap._baseTexture, which can be replaced
// during decode. pixi-tilemap skips the entire layer if even one slot is invalid.
// Keep the current atlas until a complete replacement can be bound in one pass.
export function installTilesetBarrier(runtime: any): void {
  const proto = runtime.ShaderTilemap?.prototype;
  const descriptor = proto && Object.getOwnPropertyDescriptor(proto, 'refreshTileset');
  if (!descriptor?.writable || typeof descriptor.value !== 'function') return;
  const refresh = descriptor.value;
  const pending = new WeakMap<object, { slots: any[]; tryBind: () => void }>();
  const same = (a: any[], b: any[]) => a.length === b?.length && a.every((item, i) => item === b[i]);

  proto.refreshTileset = function (this: any, ...args: any[]) {
    const slots = this.bitmaps;
    const previous = pending.get(this);
    if (previous && Array.isArray(slots) && same(previous.slots, slots)) return previous.tryBind();
    pending.delete(this);
    if (!Array.isArray(slots)) return refresh.apply(this, args);
    const waiting = new Set(slots.filter(b => typeof b?.isReady === 'function' &&
      typeof b.addLoadListener === 'function' && !b.isReady()));
    if (!waiting.size) return refresh.apply(this, args);

    // MV replaces individual slots in place when switching tilesets.
    const snapshot = slots.slice();
    // A plugin or an earlier throwing listener can interrupt MV's listener loop.
    // Notifications are hints: verify the live slots again before binding.
    let binding = false;
    const tryBind = () => {
      if (binding || pending.get(this)?.slots !== snapshot) return;
      if (this._destroyed || this.destroyed) {
        pending.delete(this);
        return;
      }
      if (!same(snapshot, this.bitmaps)) {
        proto.refreshTileset.apply(this, args);
        return;
      }
      binding = true;
      try {
        if (snapshot.some(b => typeof b?.isReady === 'function' && !b.isReady())) return;
        if (pending.get(this)?.slots !== snapshot || !same(snapshot, this.bitmaps)) return;
        refresh.apply(this, args);
        if (pending.get(this)?.slots === snapshot) pending.delete(this);
        this._needsRepaint = true;
      } finally {
        binding = false;
      }
    };
    pending.set(this, { slots: snapshot, tryBind });
    for (const bitmap of waiting) bitmap.addLoadListener(tryBind);
  };

  // Also cover plugins that evict pending bitmaps from ImageManager's cache:
  // do not reveal map characters over an uninitialized atlas on scene entry.
  const map = runtime.Scene_Map?.prototype;
  const ready = map && Object.getOwnPropertyDescriptor(map, 'isReady');
  if (ready?.writable && typeof ready.value === 'function') {
    map.isReady = function (this: any) {
      if (!ready.value.apply(this, arguments)) return false;
      const tilemap = this._spriteset?._tilemap;
      pending.get(tilemap)?.tryBind();
      return !pending.has(tilemap);
    };
  }
}
