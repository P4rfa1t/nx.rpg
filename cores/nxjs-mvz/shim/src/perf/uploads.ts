// Optional MV Pixi v4 warming only. Never intercept a render-time bind or
// suppress a dirty canvas. Queued entries don't own the source or texture.
export class UploadQueue {
  private entries = new Map<number, { bitmap: WeakRef<any>; source: WeakRef<object>; native: WeakRef<object>; age: number }>();
  private ids = new WeakMap<object, number>();
  private id = 0;
  private frame = 0;
  private paused = false;
  private cooldown = 0;
  overruns = 0;
  deferred = 0;
  private costPerMiB = 1;
  private attempted = false;
  beginFrame() { this.attempted = false; }
  maxWarmMs = 0;
  merged = 0;
  warmed = 0;
  discarded = 0;
  peak = 0;
  get size() { return this.entries.size; }

  pressure(pause: boolean) {
    this.paused = pause;
    if (pause) this.clear();
  }
  clear() {
    this.discarded += this.size;
    this.entries.clear();
  }
  offer(b: any) {
    const source = b?._image, t = b?.__baseTexture;
    if (this.paused || !source?.complete || typeof source.nativeImg !== 'object' || !source.nativeImg ||
        b.__canvas || b._loadingState !== 'loaded' || !t?.hasLoaded || t.source !== source ||
        t._glRenderTargets || t._destroyed || !t._glTextures || source.width * source.height > 512 * 512) return;
    let id = this.ids.get(t);
    if (!id) { id = ++this.id; this.ids.set(t, id); }
    const pending = this.entries.get(id);
    if (pending) {
      this.merged++;
      if (pending.bitmap.deref() === b && pending.source.deref() === source &&
          pending.native.deref() === source.nativeImg) return;
    }
    else if (this.size >= 32) { this.discarded++; return; }
    this.entries.set(id, { bitmap: new WeakRef(b), source: new WeakRef(source), native: new WeakRef(source.nativeImg), age: this.frame });
    this.peak = Math.max(this.size, this.peak);
  }
  drain(renderer: any, busy: boolean, remainingMs?: number) {
    // A plugin can call renderScene more than once in a single animation frame.
    if (remainingMs !== undefined) {
      if (this.attempted) return;
      this.attempted = true;
    }
    this.frame++;
    if (this.cooldown > 0) { this.cooldown--; return; }
    if (!this.size || this.paused) return;
    const uid = renderer?.CONTEXT_UID;
    if (uid == null || !renderer.gl || !renderer.textureManager || typeof renderer.bindTexture !== 'function') {
      this.clear(); return;
    }
    const start = performance.now();
    const budget = Math.min(1.5, remainingMs ?? 1.5);
    for (const [id, job] of this.entries) {
      const b = job.bitmap.deref(), t = b?.__baseTexture;
      if (this.frame - job.age > 90 || !t || this.ids.get(t) !== id || t._destroyed || t._glRenderTargets ||
          !t.hasLoaded || !t._glTextures || t._glTextures[uid] || b.__canvas || b._loadingState !== 'loaded' ||
          !b._image?.complete || !b._image.nativeImg || t.source !== b._image || job.source.deref() !== t.source ||
          job.native.deref() !== b._image.nativeImg) {
        this.entries.delete(id); this.discarded++; continue;
      }
      const cost = b._image.width * b._image.height * 4;
      if (!(cost > 0 && cost <= 1048576)) { this.entries.delete(id); this.discarded++; continue; }
      const estimate = Math.max(0.15, this.costPerMiB * cost / 1048576);
      if (busy || performance.now() - start + estimate > budget) {
        this.deferred++;
        this.costPerMiB = Math.max(0.25, this.costPerMiB * 0.9);
        break;
      }
      this.entries.delete(id);
      // Pixi owns its binding bookkeeping, upload, GC touch and disposal.
      const before = performance.now();
      renderer.bindTexture(t);
      const ms = performance.now() - before;
      this.maxWarmMs = Math.max(this.maxWarmMs, ms);
      if (ms > 2) { this.cooldown = ms > 8 ? 60 : 8; this.overruns++; }
      this.costPerMiB = Math.min(1.4, this.costPerMiB * 0.75 + ms * 0.25 * 1048576 / Math.max(cost, 65536));
      this.warmed++;
      break;
    }
  }
}
