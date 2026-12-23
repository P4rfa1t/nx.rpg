import { sendPointer } from '../dom/input-events';

type Trace = (line: string) => void;

// RPG Maker reads page coordinates through Graphics.pageToCanvasX/Y. The
// physical framebuffer may be stretched independently of its CSS scale.
export function pagePoint(g: any, x: number, y: number) {
  const graphics = g.Graphics;
  const canvas = graphics?._canvas ?? g.document?.getElementById?.('GameCanvas');
  const rect = canvas?.getBoundingClientRect?.();
  if (!canvas || !rect?.width || !rect.height) return { pageX: x, pageY: y };
  const scale = graphics?._realScale || 1;
  return { pageX: (canvas.offsetLeft || 0) + (x - rect.left) * canvas.width / rect.width * scale,
    pageY: (canvas.offsetTop || 0) + (y - rect.top) * canvas.height / rect.height * scale };
}

export function bridgeTouches(g: any, cancel: () => void, trace?: Trace, formTouch?: (x:number, y:number) => boolean) {
  const screen = g.screen;
  let pair: number | undefined, last: any, canvas: any;
  function finish(type: 'touchcancel' | 'touchend') {
    if (!last) return;
    const point = last;
    last = undefined;
    sendPointer(g, type, { touches: [], targetTouches: [], changedTouches: [point] }, canvas);
    trace?.(type);
    canvas = undefined;
  }
  function handle(e: any) {
    const touches = e.touches ?? [];
    if (e.type === 'touchcancel') { pair = undefined; finish('touchcancel'); return; }
    if (touches.length >= 2 || pair !== undefined) {
      finish('touchcancel');
      pair ??= Date.now();
      if (!touches.length) {
        if (Date.now() - pair < 450) cancel();
        pair = undefined;
      }
      return;
    }
    // nx.js may report a spurious end while the same finger is still down.
    if (e.type === 'touchend' && touches.length) return;
    if (!touches.length) { finish('touchend'); return; }
    const t = touches[0], x = t.clientX ?? t.screenX ?? t.pageX, y = t.clientY ?? t.screenY ?? t.pageY;
    if (!Number.isFinite(x) || !Number.isFinite(y)) return;
    if (!last && e.type !== 'touchstart') return;
    if (e.type === 'touchstart') {
      if (formTouch?.(x, y)) { finish('touchcancel'); return; }
      if (last && last.identifier === (t.identifier ?? 0)) return;
      finish('touchcancel');
      canvas = g.Graphics?._canvas ?? g.document?.getElementById?.('GameCanvas');
    }
    last = { identifier: t.identifier ?? 0, clientX: x, clientY: y, screenX: x, screenY: y,
      target: canvas, ...pagePoint(g, x, y) };
    const points = [last];
    sendPointer(g, e.type, { touches: points, targetTouches: points, changedTouches: points }, canvas);
    if (e.type === 'touchstart') trace?.(`touchstart screen=${x},${y} game=${g.TouchInput?.x},${g.TouchInput?.y}`);
  }
  const events = ['touchstart', 'touchmove', 'touchend', 'touchcancel'];
  for (const name of events) screen.addEventListener(name, handle);
  return () => {
    for (const name of events) screen.removeEventListener?.(name, handle);
    finish('touchcancel');
  };
}

// PictureCallCommon menus have no selectable window. Send normal mouse
// gestures to their visible buttons, leaving all plugin hit tests in place.
export function pictureMenu(g: any, trace?: Trace) {
  let selected: any, previous: any, held = false, direction = 0, down: any;
  let navigating = false;
  const targets: any[] = [];
  const mouse = (type: string, pos: any) => sendPointer(g, type, {
    button: 0, buttons: type === 'mousedown' ? 1 : 0, ...pos,
  }, pos.canvas);
  return (vertical: number, confirm: boolean, disposing = false) => {
    if (down && !confirm) {
      const released = down;
      down = undefined;
      mouse('mouseup', released);
      if (!disposing && previous?.deref() === g.SceneManager?._scene) mouse('click', released);
    }
    if (disposing) return false;
    const step = vertical !== direction ? vertical : 0, click = confirm && !held;
    direction = vertical; held = confirm;
    if (!vertical) navigating = false;
    if (!step && !click) return !!down || navigating;
    const scene = g.SceneManager?._scene, screen = g.$gameScreen;
    const children = scene?._spriteset?._pictureContainer?.children;
    if (!children || !screen?.getPictureCid || !g.Graphics?._canvas || g.$gameMessage?.isBusy?.() ||
        scene._messageExWindows?.some?.((w: any) => w?.pause || w?._textState || w?._choiceWindow?.active) ||
        scene._windowLayer?.children?.some((w: any) => w.visible && w.active && w.openness > 0 && typeof w.select === 'function')) return false;
    targets.length = 0;
    for (const sprite of children) {
      if (!sprite?._pictureId || !sprite.visible || !sprite.opacity || !sprite.bitmap?.isReady?.() ||
          !sprite.minX || !sprite.maxX || !sprite.minY || !sprite.maxY) continue;
      const actions = screen.getPictureCid(sprite._pictureId);
      if (actions?.[1] && actions[4] && actions[5] && sprite.maxX() > sprite.minX() && sprite.maxY() > sprite.minY()) targets.push(sprite);
    }
    // Only claim a menu cluster with a common click handler. Ignore HUD
    // controls and other isolated hotspots (e.g. a corner icon).
    let group: any, max = 0;
    for (const t of targets) {
      const command = screen.getPictureCid(t._pictureId)[1];
      let count = 0;
      for (const other of targets) if (Math.abs(t.minX() - other.minX()) < 24 &&
        screen.getPictureCid(other._pictureId)[1] === command) count++;
      if (count > max) { max = count; group = t; }
    }
    if (group) for (let i = targets.length - 1; i >= 0; i--) {
      if (Math.abs(group.minX() - targets[i].minX()) >= 24 ||
          screen.getPictureCid(group._pictureId)[1] !== screen.getPictureCid(targets[i]._pictureId)[1]) targets.splice(i, 1);
    }
    if (targets.length < 2) { if (click) trace?.(`menu candidates=${targets.length}`); targets.length = 0; return false; }
    targets.sort((a, b) => a.minY() - b.minY() || a.minX() - b.minX());
    let index = scene === previous?.deref() ? targets.findIndex(s => s._pictureId === selected) : -1;
    if (index < 0) index = step < 0 ? targets.length - 1 : 0;
    else index = (index + step + targets.length) % targets.length;
    const target = targets[index]; targets.length = 0;
    previous = new WeakRef(scene); selected = target._pictureId;
    const canvas = g.Graphics._canvas, scale = g.Graphics._realScale || 1;
    let x = (target.minX() + target.maxX()) / 2, y = (target.minY() + target.maxY()) / 2;
    // Text-only buttons often have a transparent center. Find a nearby ink
    // pixel in one bounded read, then let the plugin decide whether it hits.
    if ((click || step) && target.isValidTransparent?.() && !target.rotation && target.scale?.x === 1 && target.scale.y === 1) {
      const bitmap = target.bitmap;
      const width = Math.min(bitmap.width, 256), height = Math.min(bitmap.height, 48);
      const left = Math.floor((bitmap.width - width) / 2), top = Math.floor((bitmap.height - height) / 2);
      if (width > 0 && height > 0) {
        const pixels = bitmap._context?.getImageData?.(left, top, width, height)?.data;
        let best = Infinity;
        for (let i = 0; pixels && i < pixels.length / 4; i++) {
          if (!pixels[4 * i + 3]) continue;
          const px = i % width, py = Math.floor(i / width);
          const distance = (px - width / 2) ** 2 + (py - height / 2) ** 2;
          if (distance < best) {
            best = distance; x = target.minX() + left + px; y = target.minY() + top + py;
          }
        }
      }
    }
    const rect = canvas.getBoundingClientRect?.();
    const pos = { canvas, clientX: rect && canvas.width ? rect.left + x * rect.width / canvas.width : x,
      clientY: rect && canvas.height ? rect.top + y * rect.height / canvas.height : y,
      pageX: (canvas.offsetLeft || 0) + x * scale, pageY: (canvas.offsetTop || 0) + y * scale };
    navigating = !!vertical;
    mouse('mousemove', pos);
    if (click && !down) { down = pos; mouse('mousedown', pos); }
    trace?.(`menu ${click ? 'press' : 'hover'} picture=${selected} game=${Math.round(x)},${Math.round(y)} received=${g.TouchInput?.x},${g.TouchInput?.y}`);
    return true;
  };
}
