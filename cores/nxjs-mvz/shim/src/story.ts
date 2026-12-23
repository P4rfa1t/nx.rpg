// Observe the deepest active interpreter. Do not call plugin window factories,
// advance messages, or persist dialogue or form values.
function interpreter(g: any) {
  let it = g.$gameMap?._interpreter;
  for (let i = 0; i < 32 && it?._childInterpreter; i++) it = it._childInterpreter;
  return it;
}

export function messageWindow(scene: any, it: any) {
  const list = scene?._messageExWindows;
  const current = list?.[it?._windowId];
  const waiting = (w: any) => w && (w.pause || w._textState || w._choiceWindow?.active);
  if (waiting(current)) return current;
  return list?.find?.(waiting) ?? current ?? scene?._messageWindow;
}

// MV clears each open window's rectangle before drawing it. A later window
// can therefore cover a choice even if that window's frame opacity is zero.
// Estimate logical rectangles only, without invoking Pixi getBounds/updateTransform.
type Rect = [number, number, number, number];
function intersect(a: Rect, b: Rect): Rect {
  const x = Math.max(a[0], b[0]), y = Math.max(a[1], b[1]);
  return [x, y, Math.max(0, Math.min(a[0]+a[2], b[0]+b[2])-x),
    Math.max(0, Math.min(a[1]+a[3], b[1]+b[3])-y)];
}

function openRect(w: any, layer: any): Rect {
  const h = w.height * Math.max(0, Math.min(255, w.openness ?? 255)) / 255;
  return [(layer.x ?? 0) + w.x, (layer.y ?? 0) + w.y + (w.height-h)/2, w.width, h];
}

function choiceStats(g: any, scene: any, c: any) {
  if (!c?.active) return '';
  try {
    const layer = scene?._windowLayer, sprite = c._windowContentsSprite ?? c._contentsSprite;
    const bitmap = sprite?._bitmap, frame = sprite?._frame ?? sprite?.texture?.frame;
    const slot = layer?.children?.indexOf(c) ?? -1;
    let geometry = ' choiceVisibleRect=unknown choiceLaterOverlap=unknown';
    const width = g.Graphics?.width, height = g.Graphics?.height;
    if (slot >= 0 && [width,height,c.x,c.y,c.width,c.height].every(Number.isFinite)) {
      const bounds: Rect = [layer.x ?? 0, layer.y ?? 0, layer.width ?? width, layer.height ?? height];
      const rect = intersect(intersect(openRect(c, layer), bounds), [0,0,width,height]);
      const overlaps: number[] = [];
      for (let i = slot + 1; i < layer.children.length; i++) {
        const sibling = layer.children[i];
        if (!sibling?._isWindow || !sibling.visible || !(sibling.openness > 0)) continue;
        const overlap = intersect(rect, openRect(sibling, layer));
        if (overlap[2] > 0 && overlap[3] > 0) overlaps.push(i);
      }
      geometry = ` choiceVisibleRect=${rect.map(Math.round).join(',')} choiceLaterOverlap=${overlaps.join(',') || 'none'}`;
    }
    return ` choiceRect=${c.x},${c.y},${c.width},${c.height} choiceSlot=${slot}${geometry}` +
      ` choiceVisible=${c.visible} choiceOpen=${c.openness} choiceOpacity=${c.opacity} choiceContents=${c.contentsOpacity}` +
      ` choiceWorldAlpha=${c.worldAlpha} choiceRenderable=${c.renderable} choiceSprite=${sprite?.visible}` +
      ` choiceSpriteAlpha=${sprite?.worldAlpha} choiceSpriteRenderable=${sprite?.renderable}` +
      ` choiceFrame=${frame?.width}x${frame?.height} choiceBitmap=${bitmap?.width}x${bitmap?.height}` +
      ` choiceIndex=${c._index} choiceCount=${c._list?.length} choiceParentHidden=${!!c._messageWindow?._hideByMessageWindowHidden}` +
      ` choiceMask=${!!(c.mask || sprite?.mask || layer?.mask)} choiceLayerAlpha=${layer?.worldAlpha}` +
      ` choiceDimmer=${!!c._dimmerSprite?.visible} choiceLocked=${!!c._positionLock}`;
  } catch { return ' choiceDetails=unavailable'; }
}

export class StoryMonitor {
  private next = 0;
  private last = '';
  private since = 0;
  private logged = -Infinity;
  private lastChoice = false;
  private frames = 0;
  private previousTotal?: number;

  private presentStats() {
    // Only the performance monitor may request the destructive interval report.
    try {
      const mem = this.g.Switch?.memoryUsage?.(false);
      const total = mem?.totalPresents;
      if (Number.isSafeInteger(total) && total >= 0) {
        const before = this.previousTotal;
        this.previousTotal = total;
        const delta = before !== undefined && total >= before ? ` presentDelta=${total - before}` : '';
        const age = mem.lastPresentAgeMs;
        return `presents=${total}${delta}` + (Number.isFinite(age) && age >= 0 ? ` lastPresentAgeMs=${age}` : '');
      }
    } catch { /* Older runtimes may lack the snapshot entirely. */ }
    this.previousTotal = undefined;
    return 'presents=unavailable';
  }
  private overlay: any;
  private source: any;
  constructor(private g: any, private log?: (line: string) => void) {}

  sample(time: number, form: boolean) {
    this.frames++;
    if (!this.log || time < this.next) return;
    this.next = time + 500;
    try {
      const g = this.g, it = interpreter(g), scene = g.SceneManager?._scene;
      if (!it?._list && !form) { this.last = ''; return; }
      const raw = it?._waitMode;
      const mode = form ? 'form' : raw ? (/^[a-zA-Z_]{1,32}$/.test(raw) ? raw : 'plugin') : it?._waitCount ? 'timer' : 'event';
      const w = messageWindow(scene, it);
      const id = w?._windowId ?? it?._windowId ?? 0;
      const key = `map=${g.$gameMap?._mapId} event=${it?._eventId} index=${it?._index} command=${it?._list?.[it?._index]?.code} mode=${mode} window=${id}`;
      const choice = !!w?._choiceWindow?.active;
      if (key !== this.last || choice !== this.lastChoice) {
        this.last = key;
        this.lastChoice = choice;
        this.since = time;
      }
      const elapsed = Math.round(time - this.since);
      // Give an opening choice a frame to lay out, even after a form log.
      const delay = form ? 0 : choice ? 500 : 2000;
      const interval = this.logged >= this.since ? 15000 : choice ? 1000 : 3000;
      if (elapsed < delay || time - this.logged < interval) return;
      this.logged = time;
      const sprite = w?._windowContentsSprite ?? w?._contentsSprite;
      this.log(`[WAIT] ${key} elapsedMs=${elapsed} frames=${this.frames} ${this.presentStats()}` +
        ` remaining=${it?._waitCount ?? 0} pause=${!!w?.pause} textIndex=${w?._textState?.index ?? -1} choice=${choice}` +
        ` visible=${w?.visible} open=${w?.openness} opacity=${w?.opacity} contents=${w?.contentsOpacity} sprite=${sprite?.visible} alpha=${sprite?.worldAlpha}` +
        ` position=${w?.x},${w?.y} size=${w?.width}x${w?.height} layer=${scene?._windowLayer?.visible} brightness=${g.$gameScreen?._brightness} fade=${scene?._fadeOpacity ?? scene?._fadeSprite?.opacity}` +
        choiceStats(g, scene, w?._choiceWindow));
    } catch { /* Plugin accessors must not interrupt polling. */ }
  }

  // A read-only copy of already drawn pixels above the window filter pass.
  // Never reveal unprinted text, replace the original, or change its visibility.
  preview(held: boolean) {
    if (!held && !this.overlay) return;
    try {
      const g = this.g, scene = g.SceneManager?._scene;
      const w = held && messageWindow(scene, interpreter(g));
      const source = w?.pause && w.contents;
      if (this.overlay && (this.source !== source || this.overlay.parent !== scene)) {
        const old = this.overlay;
        this.overlay = this.source = undefined;
        old.parent?.removeChild(old);
        old.bitmap?.destroy?.();
        old.destroy?.({texture:false,baseTexture:false});
      }
      if (!source || this.overlay || !scene?.addChild || !g.Bitmap || !g.Sprite) return;
      const width = Math.min(source.width, g.Graphics.width - 24), height = Math.min(source.height, g.Graphics.height - 24);
      if (!(width > 0 && height > 0)) return;
      const copy = new g.Bitmap(width + 16, height + 16);
      copy.fillRect(0, 0, width + 16, height + 16, '#152033');
      copy.blt(source, w.origin?.x ?? 0, w.origin?.y ?? 0, width, height, 8, 8);
      const overlay = new g.Sprite(copy);
      overlay.x = Math.floor((g.Graphics.width - width - 16) / 2);
      overlay.y = Math.floor((g.Graphics.height - height - 16) / 2);
      scene.addChild(overlay);
      this.overlay = overlay;
      this.source = source;
    } catch { /* Custom renderers may not expose a readable contents bitmap. */ }
  }
}
