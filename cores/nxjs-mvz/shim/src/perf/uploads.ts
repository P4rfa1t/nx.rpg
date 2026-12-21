// Optional MV Pixi v4 warming only. Never intercept a render-time bind or
// suppress a dirty canvas. Queued entries don't own the source or texture.
export class UploadQueue {
  private entries = new Map<number, { bitmap: WeakRef<any>; source: WeakRef<object>; native: WeakRef<object>; age: number }>();
  private ids = new WeakMap<object, number>();
  private id = 0;
  private frame = 0;
  private paused = false;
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
        t._glRenderTargets || t._destroyed || !t._glTextures || source.width * source.height > 1024 * 1024) return;
    let id = this.ids.get(t);
    if (!id) { id = ++this.id; this.ids.set(t, id); }
    if (this.entries.has(id)) this.merged++;
    else if (this.size >= 32) { this.discarded++; return; }
    this.entries.set(id, { bitmap: new WeakRef(b), source: new WeakRef(source), native: new WeakRef(source.nativeImg), age: this.frame });
    this.peak = Math.max(this.size, this.peak);
  }
  drain(renderer: any, busy: boolean) {
    this.frame++;
    if (!this.size || this.paused) return;
    const uid = renderer?.CONTEXT_UID;
    if (uid == null || !renderer.gl || !renderer.textureManager || typeof renderer.bindTexture !== 'function') {
      this.clear(); return;
    }
    const start = performance.now();
    let bytes = 0, count = 0;
    for (const [id, job] of this.entries) {
      const b = job.bitmap.deref(), t = b?.__baseTexture;
      if (this.frame - job.age > 90 || !t || this.ids.get(t) !== id || t._destroyed || t._glRenderTargets ||
          !t.hasLoaded || !t._glTextures || t._glTextures[uid] || b.__canvas || b._loadingState !== 'loaded' ||
          !b._image?.complete || !b._image.nativeImg || t.source !== b._image || job.source.deref() !== t.source ||
          job.native.deref() !== b._image.nativeImg) {
        this.entries.delete(id); this.discarded++; continue;
      }
      const cost = b._image.width * b._image.height * 4;
      if (busy || count >= 2 || bytes + cost > 4194304 || performance.now() - start >= 1.5) break;
      this.entries.delete(id);
      // Pixi owns its binding bookkeeping, upload, GC touch and disposal.
      renderer.bindTexture(t);
      bytes += cost; count++; this.warmed++;
    }
  }
}
