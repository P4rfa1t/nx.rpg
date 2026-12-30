import { FormBridge, clickControl, formOf } from './forms';
import { installInputEvents, pointerType } from './input-events';
import { normalizeStructDividers } from './plugin-parameters';
import type { LaunchManifest } from '../types';
import type { CaseInsensitiveVfsImpl } from '../vfs';

/**
 * Minimal HTML5 DOM & Canvas/WebGL bridge over `nx.js` globals.
 *
 * Key `nx.js` runtime constraints handled here:
 * - `nx.js` `screen` (1280x720) allows only ONE context kind (`'2d'` OR `'webgl2'`),
 *   and does not expose `'webgl'` / `'experimental-webgl'` directly.
 * - RPG Maker MV (PixiJS v4) probes `canvas.getContext('webgl')` first:
 *   this shim maps `'webgl'` -> `screen.getContext('webgl2')` when `renderer !== 'canvas2d'`.
 * - Offscreen `document.createElement('canvas')` delegates to `nx.js` `OffscreenCanvas`
 *   (Skia 2D) for RPG Maker `Bitmap` text and window skin rendering.
 */
export interface DomShimController {
  install(manifest: LaunchManifest): void;
  evaluateIndexHtmlScripts(indexHtmlPath: string, beforeLoad?: () => void): Promise<void>;
}

// Database plugins sometimes pass an entire UTF-16 file as positional arguments.
// Limit only this method's apply path, leaving Function.prototype unchanged.
function installLargeCharCodeApply(): void {
  const convert = String.fromCharCode;
  if (Object.prototype.hasOwnProperty.call(convert, 'apply')) return;
  Object.defineProperty(convert, 'apply', {
    configurable: true, writable: true,
    value(this: Function, receiver: unknown, codes: any) {
      const batch = 8192;
      if (this !== convert || !(Array.isArray(codes) || ArrayBuffer.isView(codes)) || !('length' in codes) || Number(codes.length) <= batch) {
        return Reflect.apply(Function.prototype.apply, this, [receiver, codes]);
      }
      const length = Number(codes.length);
      const chunks: string[] = [];
      for (let i = 0; i < length; i += batch) {
        chunks.push(Reflect.apply(convert, receiver, codes instanceof Uint16Array ? codes.subarray(i, i + batch) : Array.prototype.slice.call(codes, i, i + batch)));
      }
      return chunks.join('');
    },
  });
}

export class DomShimControllerImpl implements DomShimController {
  private pendingDynamicScripts = 0;
  private evaluatingStartup = false;
  private startupTimeout: Error | null = null;
  private sceneError: string | null = null;

  get lastSceneError(): string | null {
    return this.sceneError;
  }
  onFontsChanged?: () => void;
  onMvCoreReady?: () => void;
  onMvWindowsReady?: () => void;
  onImageReady?: (ms: number, shared: boolean, image: object) => void;
  onUpload?: (duration: number, direct: boolean, imageStatus?: number, bytes?: number) => void;
  private readonly vfs: CaseInsensitiveVfsImpl;
  forms?: FormBridge;
  private onOpenSwkbd?: (initial: string, maxLen: number, mode: number) => Promise<string | null>;
  /** Diagnostics channel writing into the per-game run log (guaranteed to
   * reach the SD card even when V8 console output is not redirected). */
  private runLog?: (line: string) => void;

  constructor(
    vfs: CaseInsensitiveVfsImpl,
    onOpenSwkbd?: (initial: string, maxLen: number, mode: number) => Promise<string | null>,
    runLog?: (line: string) => void,
  ) {
    this.vfs = vfs;
    this.onOpenSwkbd = onOpenSwkbd;
    this.runLog = runLog;
  }

  install(manifest: LaunchManifest): void {
    installLargeCharCodeApply();
    const g = globalThis as any;
    const vfs = this.vfs;
    const self = this;
    const preferredRenderer = manifest.coreOptions?.mvz?.renderer ?? 'auto';
    const scr = g.screen;
    installInputEvents(g, manifest.runtime.enableTouch);
    if (manifest.runtime.enableSoftwareKeyboard && self.onOpenSwkbd) self.forms = new FormBridge(g, self.onOpenSwkbd, self.runLog);
    let listenerErrors = 0;
    function reportListener(type: string, err: unknown) {
      if (++listenerErrors > 8) return;
      try { self.runLog?.(`[WARN] listenerError type=${type} ${String(err).slice(0, 180)}`); } catch { /* diagnostics only */ }
    }

    // MV gauge plugins can leave tabs in CSS colors. nx.js shares this class
    // across screen and offscreen gradients, but parses untrimmed strings.
    const gradient = g.CanvasGradient?.prototype;
    if (typeof gradient?.addColorStop === 'function' && !gradient.__nxrpgTrimColors) {
      const addColorStop = gradient.addColorStop;
      gradient.addColorStop = function (offset: number, color: string) {
        return addColorStop.call(this, offset, typeof color === 'string' ? color.trim() : color);
      };
      Object.defineProperty(gradient, '__nxrpgTrimColors', { value: true });
    }

    const stripTopLevelUseStrict = (code: string): string => {
      // Linear O(n) scanner to strip only a leading top-level "use strict" / 'use strict'
      // directive without regex backtracking on comment-heavy files (e.g. rpg_core.js).
      let i = 0;
      const n = code.length;
      while (i < n) {
        const ch = code.charCodeAt(i);
        if (ch === 32 || ch === 9 || ch === 10 || ch === 13 || ch === 0xfeff) {
          i++;
          continue;
        }
        if (ch === 47 /* '/' */ && i + 1 < n) {
          const next = code.charCodeAt(i + 1);
          if (next === 47 /* '//' */) {
            i += 2;
            while (i < n && code.charCodeAt(i) !== 10 && code.charCodeAt(i) !== 13) i++;
            continue;
          }
          if (next === 42 /* '/*' */) {
            const end = code.indexOf('*/', i + 2);
            if (end < 0) return code;
            i = end + 2;
            continue;
          }
        }
        break;
      }
      const quote = code[i];
      if ((quote === '"' || quote === "'") && code.startsWith('use strict', i + 1)) {
        const afterQuote = i + 1 + 10;
        if (code[afterQuote] === quote) {
          let j = afterQuote + 1;
          while (j < n && (code.charCodeAt(j) === 32 || code.charCodeAt(j) === 9)) j++;
          if (code[j] === ';') return code.slice(0, i) + code.slice(j + 1);
          // Keep the string's value and line breaks when the statement uses ASI.
          // Escaping a character makes this string ineligible as a strict directive.
          return code.slice(0, i + 1) + '\\x75' + code.slice(i + 2);
        }
      }
      return code;
    };

    const runStartupScript = g.Switch?.runStartupScript;
    const evalClassicScript = (code: string) => {
      const evaluate = () => { (0, eval)(stripTopLevelUseStrict(code)); };
      if (!self.evaluatingStartup || typeof runStartupScript !== 'function') return evaluate();
      const name = g.document?.currentScript?.src ?? 'unknown';
      if (!runStartupScript(evaluate)) {
        self.startupTimeout = new Error(`Startup script timed out after 30s: ${name}`);
        throw self.startupTimeout;
      }
    };
    (this as any)._evalClassicScript = evalClassicScript;

    class ShimEventTarget {
      private _listeners = new Map<string, { fn: any; capture: boolean; once: boolean }[]>();
      addEventListener(type: string, fn: any, opts?: boolean | AddEventListenerOptions): void {
        if (!fn) return;
        const capture = typeof opts === 'boolean' ? opts : !!opts?.capture;
        const list = this._listeners.get(type) ?? [];
        if (list.some(l => l.fn === fn && l.capture === capture)) return;
        list.push({ fn, capture, once: typeof opts === 'object' && !!opts?.once });
        this._listeners.set(type, list);
      }
      removeEventListener(type: string, fn: any, opts?: boolean | EventListenerOptions): void {
        const capture = typeof opts === 'boolean' ? opts : !!opts?.capture;
        const list = this._listeners.get(type);
        if (!list) return;
        const i = list.findIndex(l => l.fn === fn && l.capture === capture);
        if (i >= 0) list.splice(i, 1);
      }
      private notifyListeners(ev: any, receiver: any, capture: boolean | undefined, stopped: () => boolean) {
        const list = this._listeners.get(ev.type);
        if (!list) return;
        for (const l of list.slice()) {
          if (stopped()) break;
          if ((capture !== undefined && capture !== l.capture) || !list.includes(l)) continue;
          if (l.once) this.removeEventListener(ev.type, l.fn, l.capture);
          try {
            if (typeof l.fn === 'function') l.fn.call(receiver, ev);
            else l.fn.handleEvent(ev);
          } catch (error) { reportListener(ev.type, error); }
        }
      }
      dispatchEvent(ev: any): boolean {
        if (!pointerType.test(ev.type)) {
          try {
            if (!ev.target) Object.defineProperty(ev, 'target', { value: this, configurable: true });
            Object.defineProperty(ev, 'currentTarget', { value: this, configurable: true });
          } catch { /* native event fields may be read-only */ }
          this.notifyListeners(ev, this, undefined, () => false);
          if (this instanceof ShimInputElement || this instanceof ShimFormElement) {
            try { if ((this as any)['on' + ev.type]?.call(this, ev) === false) ev.preventDefault?.(); }
            catch (error) { reportListener(ev.type, error); }
          }
          return !ev.defaultPrevented;
        }
        const path: ShimEventTarget[] = [this];
        if (this !== windowTarget) {
          for (let node = (this as any).parentNode; node && node !== mainDocument; node = node.parentNode) {
            if (node instanceof ShimEventTarget) path.push(node);
          }
          if (mainDocument && (this as ShimEventTarget) !== mainDocument) path.push(mainDocument);
          path.push(windowTarget);
        }
        const targetOf = (node: ShimEventTarget) => node === windowTarget ? g : node;
        const set = (key: string, value: any) => Object.defineProperty(ev, key, { value, configurable: true, writable: true });
        let stop = false, immediate = false;
        const stopped = () => immediate;
        set('target', targetOf(this));
        set('composedPath', () => path.map(targetOf));
        set('stopPropagation', () => { stop = true; });
        set('stopImmediatePropagation', () => { stop = immediate = true; });
        const visit = (node: ShimEventTarget, capture: boolean, phase: number) => {
          set('currentTarget', targetOf(node)); set('eventPhase', phase);
          node.notifyListeners(ev, targetOf(node), capture, stopped);
          if (ev.cancelBubble) stop = true;
        };
        for (let i = path.length - 1; i > 0 && !stop; i--) visit(path[i], true, 1);
        if (!stop) {
          visit(this, true, 2);
          if (!immediate) visit(this, false, 2);
          if (!immediate && ev.type === 'click' && this instanceof ShimInputElement) {
            try { if ((this as any).onclick?.call(this, ev) === false) ev.preventDefault(); }
            catch (error) { reportListener(ev.type, error); }
          }
        }
        if (ev.bubbles) for (let i = 1; i < path.length && !stop; i++) visit(path[i], false, 3);
        set('currentTarget', null); set('eventPhase', 0);
        return !ev.defaultPrevented;
      }
    }

    // Log milestones for large plugin queues, without a synchronous SD write per file.
    const pluginDecoder = new TextDecoder();
    let batchSize = 0;
    let mainDocument: ShimDocument | null = null;
    class ShimElement extends ShimEventTarget {
      static readonly ELEMENT_NODE = 1;
      static readonly DOCUMENT_NODE = 9;
      static readonly DOCUMENT_FRAGMENT_NODE = 11;
      ownerDocument: ShimDocument | null = mainDocument;
      tagName: string;
      nodeType = 1;
      style: Record<string, string | number> = {};
      id = '';
      className = '';
      private markup = '';
      textContent = '';
      clientWidth = 0;
      clientHeight = 0;
      offsetWidth = 0;
      offsetHeight = 0;
      children: ShimElement[] = [];
      parentNode: ShimElement | null = null;
      private _src = '';
      private _attrs = new Map<string, string>();
      /** Internal flag used when registering static index.html <script> tags. */
      _nxrpgStaticScript = false;
      onload: (() => void) | null = null;
      onerror: ((e?: any) => void) | null = null;
      oncontextmenu: (() => boolean) | null = null;

      constructor(tag: string, nodeType = 1) {
        super();
        this.tagName = tag.toUpperCase();
        this.nodeType = nodeType;
      }

      get nodeName(): string {
        return this.nodeType === 1 ? this.tagName : this.tagName.toLowerCase();
      }
      get lastChild(): ShimElement | null {
        return this.children.at(-1) ?? null;
      }
      get innerHTML(): string {
        return this.markup;
      }
      set innerHTML(value: string) {
        for (const child of this.children) child.parentNode = null;
        this.children = [];
        this.markup = String(value);
        // Materialize simple, inert form controls used in DOM capability tests.
        // Never evaluate scripts, event attributes or resource URLs here.
        if (!this.ownerDocument || !/^\s*<(?:form|textarea)\b/i.test(this.markup)) return;
        for (const match of this.markup.matchAll(/<(form|textarea)\b[^>]*>([^<]*)<\/\1\s*>/gi)) {
          const child = this.ownerDocument.createElement(match[1]);
          if (child instanceof ShimInputElement) child.value = child.defaultValue = match[2];
          if (match[2]) child.appendChild(this.ownerDocument.createTextNode(match[2]));
          this.appendChild(child);
        }
      }
      cloneNode(deep = false): ShimElement {
        const owner = this.ownerDocument;
        const copy = this.nodeType === 1 && owner ? owner.createElement(this.tagName) : new ShimElement(this.tagName, this.nodeType);
        copy.ownerDocument = owner;
        copy._attrs = new Map(this._attrs);
        copy.id = this.id;
        copy.className = this.className;
        copy._src = this._src;
        copy.style = { ...this.style };
        if (this instanceof ShimInputElement && copy instanceof ShimInputElement) {
          copy.type = this.type;
          copy.value = this.value;
          copy.checked = this.checked;
          copy.defaultValue = this.defaultValue;
          copy.maxLength = this.maxLength;
        }
        if (deep || this.nodeType === 3 || this.nodeType === 8) copy.textContent = this.textContent;
        if (deep) {
          copy.markup = this.markup;
          // Cloning a detached subtree must not load or execute its scripts.
          for (const child of this.children) {
            const nested = child.cloneNode(true);
            nested.parentNode = copy;
            copy.children.push(nested);
          }
        }
        return copy;
      }
      get childNodes(): ShimElement[] {
        return this.children;
      }
      get firstChild(): ShimElement | null {
        return this.children[0] ?? null;
      }
      get outerHTML(): string {
        const t = this.tagName.toLowerCase();
        const idAttr = this.id ? ` id="${this.id}"` : '';
        return `<${t}${idAttr}>${this.innerHTML}</${t}>`;
      }

      get src(): string {
        return this._src;
      }
      set src(val: string) {
        this._src = val;
      }
      appendChild(child: ShimElement): ShimElement {
        if (child.contains(this)) throw new Error('HierarchyRequestError');
        if (child.nodeType === 11) {
          for (const c of child.children.slice()) this.appendChild(c);
          return child;
        }
        child.parentNode?.removeChild(child);
        child.parentNode = this;
        this.children.push(child);
        if (this.ownerDocument === mainDocument && child.tagName === 'SCRIPT' && child.src && !child._nxrpgStaticScript) {
          if (self.pendingDynamicScripts === 0) batchSize = 0;
          ++batchSize;
          self.pendingDynamicScripts++;
          queueMicrotask(() => {
            try {
              if (self.startupTimeout) return;
              let asset: ReturnType<typeof vfs.readAssetBytes>;
              try {
                asset = vfs.readAssetBytes(child.src);
                if (!asset) throw new Error(`Script not found: ${child.src}`);
              } catch (err) {
                self.runLog?.(`[ERROR] Script load failed: ${child.src}`);
                console.error(`[nx.rpg] Script load failed: ${child.src}`, err);
                const event = { type: 'error', target: child, currentTarget: child, error: err };
                try {
                  child.onerror?.call(child, event);
                  child.dispatchEvent(event);
                } catch (handlerError) {
                  console.error(`[nx.rpg] Script error handler failed: ${child.src}`, handlerError);
                }
                return;
              }
              try {
                if (g.document) g.document.currentScript = child;
                const remaining = self.pendingDynamicScripts;
                if (batchSize > 1 && (remaining === batchSize || remaining === 1 || remaining % 32 === 0)) {
                  self.runLog?.(`[INFO] evaluating dynamic script ${child.src} remaining=${remaining}`);
                }
                const code = pluginDecoder.decode(asset.bytes);
                const repaired = normalizeStructDividers(g.PluginManager, child.src, code);
                if (repaired) self.runLog?.(`[INFO] normalized struct dividers=${repaired} plugin=${child.src}`);
                evalClassicScript(code);
              } catch (err) {
                // Browsers report execution exceptions separately from resource-load errors.
                const msg = err instanceof Error ? `${err.name}: ${err.message}` : String(err);
                self.runLog?.(`[ERROR] Script execution failed: ${child.src} (${msg})`);
                console.error(`[nx.rpg] Script execution failed: ${child.src}`, err);
                return;
              } finally {
                if (g.document) g.document.currentScript = null;
              }
              try {
                child.onload?.call(child);
                child.dispatchEvent({ type: 'load', target: child, currentTarget: child });
              } catch (err) {
                console.error(`[nx.rpg] Script load handler failed: ${child.src}`, err);
              }
            } finally {
              self.pendingDynamicScripts--;
            }
          });
        }
        return child;
      }
      removeChild(child: ShimElement): ShimElement {
        const focused = this.ownerDocument?.activeElement;
        if (focused && child.contains(focused)) focused.blur();
        this.children = this.children.filter((c) => c !== child);
        child.parentNode = null;
        return child;
      }
      insertBefore(newChild: ShimElement, refChild: ShimElement | null): ShimElement {
        if (refChild === newChild) return newChild;
        if (refChild && !this.children.includes(refChild)) throw new Error('NotFoundError');
        const nodes = newChild.nodeType === 11 ? newChild.children.slice() : [newChild];
        this.appendChild(newChild);
        if (refChild && nodes.length) {
          this.children.splice(-nodes.length, nodes.length);
          this.children.splice(this.children.indexOf(refChild), 0, ...nodes);
        }
        return newChild;
      }
      get parentElement(): ShimElement | null { return this.parentNode?.nodeType === 1 ? this.parentNode : null; }
      get nextSibling(): ShimElement | null {
        const list = this.parentNode?.children;
        return list?.[list.indexOf(this) + 1] ?? null;
      }
      get previousSibling(): ShimElement | null {
        const list = this.parentNode?.children;
        return list?.[list.indexOf(this) - 1] ?? null;
      }
      contains(node: ShimElement | null): boolean {
        for (let n = node; n; n = n.parentNode) if (n === this) return true;
        return false;
      }
      remove(): void { this.parentNode?.removeChild(this); }
      replaceChild(next: ShimElement, old: ShimElement): ShimElement {
        if (next === old) return old;
        this.insertBefore(next, old);
        return this.removeChild(old);
      }
      hasChildNodes() { return this.children.length > 0; }
      hasAttribute(name: string) { return this.getAttribute(name) !== null; }
      removeAttribute(name: string) {
        const k = name.toLowerCase();
        this._attrs.delete(k);
        if (k === 'id') this.id = '';
        if (k === 'class') this.className = '';
        if (k === 'src') this.src = '';
        if (this instanceof ShimInputElement) {
          if (k === 'disabled') this.disabled = false;
          if (k === 'readonly') this.readOnly = false;
          if (k === 'maxlength') this.maxLength = -1;
        }
        if (k === 'checked' && this instanceof ShimInputElement) this.checked = false;
      }
      getElementsByClassName(name: string) {
        const tokens = name.trim().split(/\s+/);
        return this.collectDescendants(el => tokens.every(t => t && el.className.split(/\s+/).includes(t)));
      }
      requestFullscreen(): Promise<void> {
        this.ownerDocument?.setFullscreen(this);
        return Promise.resolve();
      }
      requestFullScreen() { return this.requestFullscreen(); }
      webkitRequestFullScreen() { return this.requestFullscreen(); }
      webkitRequestFullscreen() { return this.requestFullscreen(); }
      mozRequestFullScreen() { return this.requestFullscreen(); }
      msRequestFullscreen() { return this.requestFullscreen(); }
      setAttribute(name: string, value: string): void {
        const k = String(name).toLowerCase();
        const v = String(value);
        this._attrs.set(k, v);
        if (k === 'id') this.id = v;
        if (k === 'class') this.className = v;
        if (k === 'src') this.src = v;
        if (this instanceof ShimInputElement) {
          if (k === 'type') this.type = v.toLowerCase();
          if (k === 'maxlength' && /^\d+$/.test(v)) this.maxLength = Number(v);
          if (k === 'inputmode') this.inputMode = v;
          if (k === 'disabled') this.disabled = true;
          if (k === 'readonly') this.readOnly = true;
          if (k === 'checked') this.checked = true;
          if (k === 'value') this.value = this.defaultValue = v;
        }
      }
      getAttribute(name: string): string | null {
        const k = String(name).toLowerCase();
        if (k === 'id') return this.id || (this._attrs.has(k) ? '' : null);
        if (k === 'class') return this.className || (this._attrs.has(k) ? '' : null);
        if (k === 'src') return this.src || (this._attrs.has(k) ? '' : null);
        return this._attrs.get(k) ?? null;
      }
      getAttributeNames(): string[] {
        return [...this._attrs.keys()];
      }
      get classList() {
        const read = () => new Set(this.className.split(/\s+/).filter(Boolean));
        const write = (names: Set<string>) => this.setAttribute('class', [...names].join(' '));
        return {
          get length() { return read().size; },
          item: (index: number) => [...read()][index] ?? null,
          contains: (name: string) => read().has(name),
          add: (...names: string[]) => write(new Set([...read(), ...names])),
          remove: (...names: string[]) => { const list = read(); names.forEach(n => list.delete(n)); write(list); },
          toggle: (name: string, force?: boolean) => {
            const list = read(), add = force ?? !list.has(name);
            if (add) list.add(name); else list.delete(name);
            write(list);
            return add;
          },
        };
      }
      focus(): void {
        const doc = this.ownerDocument;
        if (!doc || doc.activeElement === this) return;
        doc.activeElement?.blur();
        doc.activeElement = this;
        this.dispatchEvent({ type: 'focus' });
      }
      blur(): void {
        const doc = this.ownerDocument;
        if (doc?.activeElement === this) {
          doc.activeElement = doc.body;
          if (this instanceof ShimInputElement) self.forms?.clear();
          this.dispatchEvent({ type: 'blur' });
        }
      }
      getBoundingClientRect() {
        return { left: 0, top: 0, width: scr?.width ?? 1280, height: scr?.height ?? 720 };
      }

      private collectDescendants(pred: (el: ShimElement) => boolean, out: ShimElement[] = []): ShimElement[] {
        for (const child of this.children) {
          if (child.nodeType === 1 && pred(child)) {
            out.push(child);
          }
          child.collectDescendants(pred, out);
        }
        return out;
      }

      getElementsByTagName(tagName: string): ShimElement[] & { item(index: number): ShimElement | null } {
        const upper = String(tagName).toUpperCase();
        const matches = this.collectDescendants((el) => upper === '*' || el.tagName === upper);
        const col = matches as ShimElement[] & { item(index: number): ShimElement | null };
        col.item = (index: number) => col[index] ?? null;
        return col;
      }

      getElementById(id: string): ShimElement | null {
        const target = String(id);
        return this.collectDescendants((el) => el.id === target)[0] ?? null;
      }

      querySelectorAll(selector: string): ShimElement[] {
        const sel = String(selector).trim();
        if (!sel) return [];
        if (sel.startsWith('#')) {
          const id = sel.slice(1);
          return this.collectDescendants((el) => el.id === id);
        }
        if (sel.startsWith('.')) {
          const cls = sel.slice(1);
          return this.collectDescendants((el) => el.className.split(/\s+/).includes(cls));
        }
        const upper = sel.toUpperCase();
        return this.collectDescendants((el) => upper === '*' || el.tagName === upper);
      }

      querySelector(selector: string): ShimElement | null {
        return this.querySelectorAll(selector)[0] ?? null;
      }
    }

    let primaryWebglCanvas: ShimCanvas | null = null;
    let primary2dCanvas: ShimCanvas | null = null;

    let lastWidth = 0, lastHeight = 0, lastScreenWidth = 0, lastScreenHeight = 0;
    let lastMode: string | undefined, lastInteger: boolean | undefined;
    const frameRect = { x: 0, y: 0, scaleX: 1, scaleY: 1 };
    function screenFrame(width: number, height: number, screenWidth: number, screenHeight: number) {
      const mode = manifest.video?.scalingMode ?? 'fit';
      const integer = manifest.video?.integerScale;
      if (width === lastWidth && height === lastHeight && screenWidth === lastScreenWidth &&
          screenHeight === lastScreenHeight && mode === lastMode && integer === lastInteger) return frameRect;
      lastWidth = width; lastHeight = height;
      lastScreenWidth = screenWidth; lastScreenHeight = screenHeight;
      lastMode = mode; lastInteger = integer;
      const fit = Math.min(screenWidth / width, screenHeight / height);
      if (screenWidth && screenHeight) self.runLog?.(`[INFO] viewport canvas=${width}x${height} screen=${screenWidth}x${screenHeight} mode=${mode} integer=${!!integer}`);
      const scale = mode === 'native' ? 1 : integer && fit >= 2 ? Math.floor(fit) : fit;
      frameRect.x = mode === 'stretch' ? 0 : Math.floor((screenWidth - width * scale) / 2);
      frameRect.y = mode === 'stretch' ? 0 : Math.floor((screenHeight - height * scale) / 2);
      frameRect.scaleX = mode === 'stretch' ? screenWidth / width : scale;
      frameRect.scaleY = mode === 'stretch' ? screenHeight / height : scale;
      return frameRect;
    }

    class ShimCanvas extends ShimElement {
      resizeSerial = 0;
      private _width = 816;
      private _height = 624;
      private _offscreen: any = null;

      constructor() {
        super('CANVAS');
      }

      get offsetLeft() { return this.getBoundingClientRect().left; }
      get offsetTop() { return this.getBoundingClientRect().top; }
      override getBoundingClientRect() {
        if (this.id !== 'GameCanvas' && this.id !== 'gameCanvas' && this !== primaryWebglCanvas && this !== primary2dCanvas) return super.getBoundingClientRect();
        const frame = screenFrame(this.width || 1, this.height || 1, scr?.width || 1280, scr?.height || 720);
        return { left: frame.x, top: frame.y, width: Math.round(this.width * frame.scaleX), height: Math.round(this.height * frame.scaleY) };
      }
      get width(): number {
        return this._width;
      }
      set width(v: number) {
        this._width = Number.isFinite(+v) ? Math.max(0, Math.trunc(+v)) : 0;
        this.resizeSerial++;
        if (this._offscreen) this._offscreen.width = this._width;
      }
      get height(): number {
        return this._height;
      }
      set height(v: number) {
        this._height = Number.isFinite(+v) ? Math.max(0, Math.trunc(+v)) : 0;
        this.resizeSerial++;
        if (this._offscreen) this._offscreen.height = this._height;
      }

      /* Native surface backing this shim canvas. Skia's drawImage /
       * createPattern reject plain JS objects ("Image or Canvas expected"),
       * so 2D contexts must unwrap ShimCanvas/ShimImage before native calls
       * (PixiJS v4 probes blend modes by canvas→canvas drawImage at load). */
      ensureNativeSurface(): any {
        if (!this._offscreen && typeof g.OffscreenCanvas === 'function') {
          this._offscreen = new g.OffscreenCanvas(this._width || 1, this._height || 1);
        }
        return this._offscreen;
      }

      toBlob(callback: (blob: Blob | null) => void, type = 'image/png', quality?: number): void {
        if (!this.width || !this.height) { queueMicrotask(() => callback(null)); return; }
        const surface = this.ensureNativeSurface();
        const options = { type: String(type).toLowerCase(), quality:
          typeof quality === 'number' && quality >= 0 && quality <= 1 ? quality : undefined };
        surface.convertToBlob(options).then(callback, () => callback(null));
      }

      // MV save plugins synchronously encode a scaled 2D bitmap for the slot index.
      toDataURL(type = 'image/png', quality?: number): string {
        if (!this.width || !this.height) return 'data:,';
        const surface = this.ensureNativeSurface();
        const mime = String(type).toLowerCase();
        // Omit invalid quality entirely so nx.js uses the encoder default.
        return typeof quality === 'number' && quality >= 0 && quality <= 1
          ? surface.toDataURL(mime, quality) : surface.toDataURL(mime);
      }

      getContext(contextId: string, _opts?: any): any {
        const lower = String(contextId).toLowerCase();
        const wantsWebgl =
          lower === 'webgl2' || lower === 'webgl' || lower === 'experimental-webgl';

        if (wantsWebgl && preferredRenderer !== 'canvas2d' && scr) {
          const gl = scr.getContext('webgl2');
          if (gl) {
            if ((this.id === 'GameCanvas' || this.id === 'gameCanvas') || (this.parentNode !== null && !primaryWebglCanvas)) {
              primaryWebglCanvas = this;
            }
            return wrapWebGL2Context(gl);
          }
        }

        if (lower !== '2d') return null;

        const native = this.ensureNativeSurface();
        const context = native?.getContext('2d');
        const isMainScreenCanvas = (this.id === 'GameCanvas' || this.id === 'gameCanvas') ||
          (preferredRenderer === 'canvas2d' && this.parentNode !== null);
        if (context && isMainScreenCanvas && scr && !primaryWebglCanvas && !primary2dCanvas) {
          const screenContext = scr.getContext('2d');
          if (screenContext) {
            primary2dCanvas = this;
            const present = () => {
              const { width, height } = this;
              if (width > 0 && height > 0) {
                const frame = screenFrame(width, height, scr.width, scr.height);
                screenContext.fillStyle = '#000';
                screenContext.fillRect(0, 0, scr.width, scr.height);
                screenContext.drawImage(native, frame.x, frame.y, width * frame.scaleX, height * frame.scaleY);
              }
              g.requestAnimationFrame(present);
            };
            g.requestAnimationFrame(present);
          }
        }
        return context ? wrap2dContext(context) : null;
      }
    }

    /* nx.js native Image / OffscreenCanvas instances live one hop inside our
     * shim elements; unwrap them so native 2D/WebGL2 calls never see a plain object. */
    function unwrapCanvasSource(src: any): any {
      if (!src) return src;
      if (src instanceof ShimCanvas) return src.ensureNativeSurface();
      if (src instanceof ShimImage) return src.nativeImg;
      if (src instanceof ShimVideoElement) return src.nativeMedia;
      return src;
    }

    function wrapWebGL2Context(nativeGl: any): any {
      if (!nativeGl || (nativeGl as any).__nxrpgUnwrapped) return nativeGl;
      const gl = nativeGl as any;
      if (typeof gl.bindFramebuffer === 'function' && typeof gl.viewport === 'function') {
        let drawingToScreen = true;
        const bindFramebuffer = gl.bindFramebuffer.bind(gl);
        gl.bindFramebuffer = (target: number, framebuffer: unknown) => {
          bindFramebuffer(target, framebuffer);
          if (target === gl.FRAMEBUFFER || target === gl.DRAW_FRAMEBUFFER) {
            drawingToScreen = framebuffer == null;
          }
        };

        // Pixi uses logical canvas coordinates. Transform only the window framebuffer;
        // render textures and their filter/scissor passes keep their own pixel sizes.
        for (const method of ['viewport', 'scissor'] as const) {
          if (typeof gl[method] !== 'function') continue;
          const apply = gl[method].bind(gl);
          gl[method] = (x: number, y: number, width: number, height: number) => {
            const canvas = primaryWebglCanvas;
            if (!drawingToScreen || !canvas || canvas.width <= 0 || canvas.height <= 0) {
              apply(x, y, width, height);
              return;
            }
            const frame = screenFrame(canvas.width, canvas.height, gl.drawingBufferWidth, gl.drawingBufferHeight);
            const left = Math.round(x * frame.scaleX);
            const bottom = Math.round(y * frame.scaleY);
            apply(frame.x + left, frame.y + bottom,
              Math.round((x + width) * frame.scaleX) - left,
              Math.round((y + height) * frame.scaleY) - bottom);
          };
        }
      }
      // nx.js rasterizes TexImageSource through a new OffscreenCanvas. A 2D
      // canvas already has readable RGBA pixels. Fetch them once, never cache
      // mutable content, and let native GL handle unpack/alpha/flip as usual.
      function canvasPixels(src: any, format: number, type: number): Uint8Array | null {
        if (!(src instanceof ShimCanvas) || format !== 0x1908 || type !== 0x1401 ||
            !src.width || !src.height || src === primaryWebglCanvas) return null;
        const surface = src.ensureNativeSurface();
        const ctx = surface?.getContext('2d');
        if (typeof ctx?.getImageData !== 'function') return null;
        const pixels = ctx.getImageData(0, 0, src.width, src.height)?.data;
        if (!(pixels instanceof Uint8ClampedArray) || pixels.length !== src.width * src.height * 4) return null;
        return new Uint8Array(pixels.buffer, pixels.byteOffset, pixels.byteLength);
      }
      // Never defer a visible upload. The native path validates unpack state,
      // pixel ownership and the actual GL binding before reporting a hit.
      function nativeUpload(src: any, target: number, level: number, format: number,
                            type: number, sub: boolean, start: number): boolean {
        if (target !== 0x0de1 || level !== 0 || format !== 0x1908 || type !== 0x1401 ||
            typeof gl.nxrpgUploadImage !== 'function') return false;
        let native;
        if (src instanceof ShimImage && src.complete) native = src.nativeImg;
        else if (src instanceof ShimCanvas && src !== primaryWebglCanvas && src.width && src.height) {
          native = src.ensureNativeSurface();
        }
        if (!native) return false;
        const status = gl.nxrpgUploadImage(native, sub);
        if (status !== 1 && status !== 2 && status !== 3) return false;
        self.onUpload?.(performance.now() - start, true, status, src.width * src.height * 4);
        return true;
      }
      // Fixed arity for Pixi's hot paths. Preserve every other overload,
      // including typed arrays, PBO offsets and WebGL2 srcOffset.
      if (typeof gl.texImage2D === 'function') {
        const upload = gl.texImage2D.bind(gl);
        gl.texImage2D = function (target: number, level: number, internal: number, format: number, type: number, src: any) {
          if (arguments.length !== 6) {
            if (arguments.length === 9) arguments[8] = unwrapCanvasSource(arguments[8]);
            return upload.apply(null, arguments);
          }
          const start = performance.now();
          if (internal === format && nativeUpload(src, target, level, format, type, false, start)) return;
          const pixels = canvasPixels(src, format, type);
          const result = pixels ? upload(target, level, internal, src.width, src.height, 0, format, type, pixels)
            : upload(target, level, internal, format, type, unwrapCanvasSource(src));
          self.onUpload?.(performance.now() - start, !!pixels);
          return result;
        };
      }
      if (typeof gl.texSubImage2D === 'function') {
        const update = gl.texSubImage2D.bind(gl);
        gl.texSubImage2D = function (target: number, level: number, x: number, y: number, format: number, type: number, src: any) {
          if (arguments.length !== 7) {
            if (arguments.length === 9) arguments[8] = unwrapCanvasSource(arguments[8]);
            return update.apply(null, arguments);
          }
          const start = performance.now();
          if (x === 0 && y === 0 && nativeUpload(src, target, level, format, type, true, start)) return;
          const pixels = canvasPixels(src, format, type);
          const result = pixels ? update(target, level, x, y, src.width, src.height, format, type, pixels)
            : update(target, level, x, y, format, type, unwrapCanvasSource(src));
          self.onUpload?.(performance.now() - start, !!pixels);
          return result;
        };
      }
      gl.__nxrpgUnwrapped = true;
      return gl;
    }

    let loggedLoadingWait = false;
    function wrap2dContext(nativeCtx: any): any {
      if (!nativeCtx || (nativeCtx as any).__nxrpgUnwrapped) return nativeCtx;
      const ctx = nativeCtx as any;
      if (typeof ctx.drawImage === 'function') {
        const origDrawImage = ctx.drawImage.bind(ctx);
        ctx.drawImage = function (src: any, x: number, y: number, w: number, h: number, dx: number, dy: number, dw: number, dh: number) {
          // MV repaints the loading overlay before async decode can finish.
          // Like a browser, draw no pixels until this image generation is ready.
          if (src instanceof ShimImage && (!src.complete || !src.nativeImg)) {
            if (!loggedLoadingWait && src.src === 'img/system/Loading.png') {
              loggedLoadingWait = true;
              self.runLog?.('[INFO] loading image draw deferred');
            }
            return;
          }
          // Avoid a rest array and spread for every tile or window slice.
          const source = unwrapCanvasSource(src);
          switch (arguments.length) {
            case 3: return origDrawImage(source, x, y);
            case 5: return origDrawImage(source, x, y, w, h);
            case 9: return origDrawImage(source, x, y, w, h, dx, dy, dw, dh);
            default:
              if (arguments.length) arguments[0] = source;
              return origDrawImage.apply(null, arguments);
          }
        };
      }
      if (typeof ctx.createPattern === 'function') {
        const origCreatePattern = ctx.createPattern.bind(ctx);
        ctx.createPattern = (src: any, ...rest: any[]) =>
          origCreatePattern(unwrapCanvasSource(src), ...rest);
      }
      // nx.js Skia 2D context returns without setting a font if none of the
      // requested font-family names are registered in globalThis.fonts.
      // Appending `, sans-serif` guarantees fallback to Switch system-ui text.
      const proto = Object.getPrototypeOf(ctx);
      const fontDesc =
        Object.getOwnPropertyDescriptor(ctx, 'font') ??
        (proto ? Object.getOwnPropertyDescriptor(proto, 'font') : undefined);
      if (fontDesc?.set && fontDesc?.get) {
        const origSet = fontDesc.set;
        const origGet = fontDesc.get;
        Object.defineProperty(ctx, 'font', {
          configurable: true,
          enumerable: true,
          get() {
            return origGet.call(ctx);
          },
          set(val: string) {
            const s = String(val ?? '10px sans-serif');
            const withFallback = /sans-serif|system-ui|serif|monospace/i.test(s)
              ? s
              : `${s}, sans-serif`;
            origSet.call(ctx, withFallback);
          },
        });
      }
      ctx.__nxrpgUnwrapped = true;
      return ctx;
    }

    class ShimFormElement extends ShimElement {
      requestSubmit(submitter?: ShimElement) {
        this.dispatchEvent(Object.assign(new g.Event('submit', { cancelable:true }), {submitter}));
      }
      submit() { this.requestSubmit(); }
    }
    class ShimInputElement extends ShimElement {
      value = '';
      maxLength = -1;
      type = 'text';
      inputMode = '';
      disabled = false;
      readOnly = false;
      checked = false;
      defaultValue = '';
      get form() { return formOf(this) ?? null; }
      click() { clickControl(this); }
      override focus(): void {
        if (this.disabled) return;
        super.focus();
        if (this.ownerDocument?.activeElement === this) self.forms?.focus(this);
      }
    }
    class ShimButtonElement extends ShimInputElement { override type = 'submit'; }

    const NativeImage = g.Image;
    // Only share in-flight local image loads. Blob URLs are owned by the
    // caller, and decoded pixels must not become a permanent second cache.
    const pendingImages = new Map<string, Promise<any>>();
    // Limit outstanding reads + decodes together so slow decoders cannot
    // accumulate an unbounded queue of compressed buffers and blob URLs.
    const waiting: Array<() => void> = [], critical: Array<() => void> = [];
    let expedited = false;
    let activeImages = 0;
    function pumpImages() {
      while ((waiting.length || critical.length) && activeImages < (vfs.prefetchPaused ? 1 : 3)) {
        activeImages++;
        expedited = critical.length > 0 && (!waiting.length || !expedited);
        (expedited ? critical : waiting).shift()!();
      }
    }
    const withDecodeSlot = (decode: () => Promise<any>, urgent = false) => {
      const queued = performance.now();
      const slot = new Promise<void>(resolve => {
        (urgent ? critical : waiting).push(() => {
          vfs.imageWaitMaxMs = Math.max(vfs.imageWaitMaxMs, performance.now() - queued);
          resolve();
        });
        pumpImages();
      });
      return slot.then(decode).finally(() => { activeImages--; pumpImages(); });
    };
    const loadImage = (url: string): Promise<any> => {
      const cached = pendingImages.get(url);
      if (cached) return cached;
      const urgent = /(?:^|\/)img\/system\/(?:loading|window)\.png$/i.test(url);
      let decoding = 0;
      const job = withDecodeSlot(() => vfs.readAssetAsync(url).then(asset => {
        decoding = performance.now();
        if (!asset) throw new Error(`Image not found: ${url}`);
        // Only transfer exclusive full reads. Shared adapters, views and
        // game-owned blob URLs retain their existing browser semantics.
        const bytes = asset.bytes;
        if (asset.owned && !bytes.byteOffset && bytes.byteLength === bytes.buffer.byteLength &&
            typeof NativeImage.nxrpgDecode === 'function') {
          const length = bytes.byteLength;
          return NativeImage.nxrpgDecode(bytes.buffer).then((image: any) => {
            vfs.directImages++;
            vfs.directImageBytes += length;
            return image;
          });
        }
        return new Promise((resolve, reject) => {
          const image = new NativeImage();
          const objectUrl = URL.createObjectURL(new Blob([asset.bytes as any], { type: asset.mime }));
          const release = () => {
            image.onload = image.onerror = null;
            URL.revokeObjectURL(objectUrl);
          };
          image.onload = () => { release(); resolve(image); };
          image.onerror = (error: unknown) => { release(); reject(error); };
          try { image.src = objectUrl; } catch (error) { release(); reject(error); }
        });
      }), urgent).finally(() => {
        if (decoding) vfs.decodeMaxMs = Math.max(vfs.decodeMaxMs, performance.now() - decoding);
        pendingImages.delete(url);
      });
      pendingImages.set(url, job);
      return job;
    };
    class ShimImage extends ShimElement {
      complete = false;
      naturalWidth = 0;
      naturalHeight = 0;
      nativeImg: any = null;

      constructor() {
        super('IMG');
      }

      get width(): number {
        return this.naturalWidth;
      }
      get height(): number {
        return this.naturalHeight;
      }

      override get src(): string {
        return super.src;
      }
      private cancelPending?: () => void;
      private generation = 0;

      override set src(val: string) {
        const generation = ++this.generation;
        this.cancelPending?.();
        this.nativeImg = null;
        this.naturalWidth = this.naturalHeight = 0;
        super.src = val;
        this.complete = false;
        if (!val) return; // MV releases pooled images by assigning an empty src.
        const fail = (error: unknown) => {
          if (generation !== this.generation) return;
          if (val === 'img/system/Loading.png') self.runLog?.(`[WARN] loading image failed: ${String(error).slice(0, 160)}`);
          this.onerror?.(error);
          this.dispatchEvent({ type: 'error' });
        };
        if (typeof NativeImage !== 'function') {
          queueMicrotask(() => fail(new Error('Native image decoder unavailable')));
          return;
        }
        const start = performance.now();
        const ready = (img: any, shared: boolean) => {
          if (generation !== this.generation) return;
          self.onImageReady?.(performance.now() - start, shared, this);
          this.nativeImg = img;
          this.naturalWidth = img.width ?? img.naturalWidth ?? 0;
          this.naturalHeight = img.height ?? img.naturalHeight ?? 0;
          this.complete = true;
          if (val === 'img/system/Loading.png') self.runLog?.(`[INFO] loading image ready ${this.naturalWidth}x${this.naturalHeight}`);
          this.onload?.();
          this.dispatchEvent({ type: 'load' });
        };
        if (vfs.hasAsyncReads && !val.startsWith('blob:') && !val.startsWith('data:')) {
          const shared = pendingImages.has(val);
          void loadImage(val).then(img => ready(img, shared), fail);
          return;
        }
        // MV's own decrypter produces game-owned Blob URLs. Capture the
        // Blob synchronously, never revoke it or detach the game's buffer.
        if (val.startsWith('blob:') && typeof NativeImage.nxrpgBlob === 'function') {
          const decode = NativeImage.nxrpgBlob(val);
          if (decode) {
            void withDecodeSlot(async () => {
              if (generation !== this.generation) return null;
              const then = performance.now();
              try { return await decode(); }
              finally { vfs.decodeMaxMs = Math.max(vfs.decodeMaxMs, performance.now() - then); }
            })
              .then(img => { if (img) { vfs.blobImages++; ready(img, false); } }, fail);
            return;
          }
        }
        const img = new NativeImage();
        let owned: string | undefined;
        if (!val.startsWith('blob:') && !val.startsWith('data:')) {
          const asset = vfs.readAssetBytes(val);
          if (!asset) {
            queueMicrotask(() => fail(new Error(`Image not found: ${val}`)));
            return;
          }
          owned = URL.createObjectURL(new Blob([asset.bytes as any], { type: asset.mime }));
        }
        this.nativeImg = img;
        // nx.js keeps a strong reference to each object URL until revoked.
        // URLs supplied by the game (notably MV Decrypter) belong to the caller.
        const release = () => {
          if (this.cancelPending !== release) return false;
          this.cancelPending = undefined;
          img.onload = img.onerror = null;
          if (owned) URL.revokeObjectURL(owned);
          return true;
        };
        this.cancelPending = release;
        img.onload = () => {
          if (!release()) return;
          ready(img, false);
        };
        img.onerror = (error: unknown) => {
          if (!release()) return;
          this.nativeImg = null;
          fail(error);
        };
        try {
          img.src = owned ?? val;
        } catch (error) {
          if (!release()) throw error;
          this.nativeImg = null;
          queueMicrotask(() => fail(error));
        }
      }
    }

    // RPG Maker MV's Utils.isOptionValid() reads `location.search` and SceneManager
    // calls `location.reload()`. Provide a synthetic browser Location & History so
    // MV core scripts and plugins never throw ReferenceError: location is not defined.
    if (!g.location) {
      g.location = {
        href: 'app://nx.rpg/index.html',
        protocol: 'app:',
        host: 'nx.rpg',
        hostname: 'nx.rpg',
        port: '',
        pathname: '/index.html',
        search: '',
        hash: '',
        origin: 'app://nx.rpg',
        assign: () => {},
        replace: () => {},
        reload: () => {},
        toString() {
          return this.href;
        },
      };
    }

    // Native media resolves relative paths against romfs:/main.js. Only pass
    // indexed game files (or caller-owned in-memory URLs) to native decoders.
    class ShimMediaElement extends ShimElement {
      nativeMedia: any;
      private requested = '';
      private gain = 1;
      private silent = false;
      private repeat = false;
      private pending = false;
      autoplay = false;
      preload = 'auto';
      error: unknown = null;
      override get src() { return this.requested; }
      override set src(value: string) {
        this.pause();
        this.nativeMedia = null;
        this.requested = String(value);
        this.error = null;
        this.pending = !!value;
        if (value) queueMicrotask(() => { if (this.pending) this.load(); });
      }
      get currentSrc() { return this.nativeMedia?.currentSrc ?? ''; }
      get paused() { return this.nativeMedia?.paused ?? true; }
      get ended() { return this.nativeMedia?.ended ?? false; }
      get duration() { return this.nativeMedia?.duration ?? NaN; }
      get readyState() { return this.nativeMedia?.readyState ?? 0; }
      get currentTime() { return this.nativeMedia?.currentTime ?? 0; }
      set currentTime(v: number) { if (this.nativeMedia) this.nativeMedia.currentTime = v; }
      get loop() { return this.repeat; }
      set loop(v: boolean) { this.repeat = !!v; if (this.nativeMedia) this.nativeMedia.loop = this.repeat; }
      get muted() { return this.silent; }
      set muted(v: boolean) { this.silent = !!v; this.volume = this.gain; }
      get volume() { return this.gain; }
      set volume(v: number) {
        this.gain = Math.min(1, Math.max(0, v));
        if (this.nativeMedia) this.nativeMedia.volume = this.silent ? 0 : this.gain;
      }
      private notify(type: string, error?: unknown) {
        if (type === 'error') this.error = error ?? new Error('Media unavailable');
        const event = { type, target: this, currentTarget: this, error };
        (this as any)['on' + type]?.call(this, event);
        this.dispatchEvent(event);
      }
      load() {
        this.pending = false;
        this.pause();
        this.nativeMedia = null;
        if (!this.requested) return;
        const source = /^(blob|data):/.test(this.requested) ? this.requested : vfs.resolveAssetPath(this.requested);
        const Ctor = this.tagName === 'VIDEO' ? g.Video : g.Audio;
        if (!source || typeof Ctor !== 'function') {
          const requested = this.requested;
          queueMicrotask(() => { if (requested === this.requested && !this.nativeMedia) this.notify('error'); });
          return;
        }
        const media = this.nativeMedia = new Ctor();
        media.volume = this.silent ? 0 : this.gain;
        media.loop = this.repeat;
        let loaded = false;
        for (const type of ['loadedmetadata', 'loadeddata', 'canplay', 'canplaythrough', 'play', 'pause',
          'timeupdate', 'seeking', 'seeked', 'ended', 'error']) {
          media.addEventListener(type, (event: any) => {
            if (media !== this.nativeMedia) return;
            if (!loaded && ['loadeddata', 'canplay', 'canplaythrough'].includes(type)) {
              loaded = true;
              this.notify('loadeddata');
              if (media !== this.nativeMedia) return;
              if (this.autoplay && this.paused) void this.play().catch(() => {});
            }
            if (type !== 'loadeddata') this.notify(type, event?.error);
          });
        }
        // Escape URL delimiters in actual filenames without double-encoding blob URLs.
        media.src = source.startsWith('sdmc:/') ? encodeURI(source).replace(/#/g, '%23').replace(/\?/g, '%3F') : source;
      }
      play(): Promise<void> {
        if (this.pending) this.load();
        if (!this.nativeMedia) return Promise.reject(new Error('Media source unavailable'));
        return this.nativeMedia.play();
      }
      pause(): void { this.nativeMedia?.pause(); }
    }
    class ShimVideoElement extends ShimMediaElement {
      width = 0;
      height = 0;
      constructor() { super('VIDEO'); }
      // A Switch framebuffer has no browser compositor. Present the game
      // movie on the existing Pixi renderer, leaving render targets alone.
      private detach?: () => void;
      override pause() { this.detach?.(); super.pause(); }
      override async play() {
        // MV probes video playback on the first key/mouse/touch event before
        // assigning a URL. nx.js needs no gesture unlock. Do not queue a play
        // for the next movie or mask errors for an actual requested source.
        if (!this.src) return;
        const playing = super.play();
        const media = this.nativeMedia;
        await playing;
        if (media !== this.nativeMedia || this.paused || this.detach || this.id.toLowerCase() !== 'gamevideo') return;
        const renderer = g.Graphics?._app?.renderer ?? g.Graphics?._renderer;
        const pixi = g.PIXI;
        if (!renderer?.render || !pixi?.Sprite || !pixi.Texture) return;
        const original = renderer.render;
        const canvas = new ShimCanvas();
        let sprite: any;
        const video = this;
        function present(this: any, scene: any, target: any) {
          if (target || video.paused || !video.videoWidth || !video.videoHeight || video.readyState < 2 ||
              Number(video.style.opacity) === 0 || video.style.visibility === 'hidden') {
            return original.apply(this, arguments);
          }
          if (!sprite) {
            const w = g.Graphics.width || video.videoWidth, h = g.Graphics.height || video.videoHeight;
            const scale = Math.min(w / video.videoWidth, h / video.videoHeight);
            canvas.width = w;
            canvas.height = h;
            const texture = pixi.Texture.fromCanvas?.(canvas) ?? pixi.Texture.from(canvas);
            sprite = new pixi.Sprite(texture);
            sprite.movieRect = [(w - video.videoWidth * scale) / 2, (h - video.videoHeight * scale) / 2,
              video.videoWidth * scale, video.videoHeight * scale];
          }
          const ctx = canvas.getContext('2d');
          ctx.drawImage(media, ...sprite.movieRect);
          sprite.texture.baseTexture.update();
          return original.call(this, sprite);
        }
        renderer.render = present;
        const detach = () => {
          if (renderer.render === present) renderer.render = original;
          media.removeEventListener('ended', detach);
          media.removeEventListener('error', detach);
          this.detach = undefined;
          sprite?.destroy({ texture: true, baseTexture: true });
        };
        this.detach = detach;
        media.addEventListener('ended', detach);
        media.addEventListener('error', detach);
      }
      get videoWidth() { return this.nativeMedia?.videoWidth ?? 0; }
      get videoHeight() { return this.nativeMedia?.videoHeight ?? 0; }
      canPlayType(type = '') { return /webm|mp4/i.test(type) && typeof g.Video === 'function' ? 'maybe' : ''; }
    }
    class ShimAudioElement extends ShimMediaElement {
      constructor() { super('AUDIO'); }
      canPlayType(type = '') { return /ogg|vorbis|opus|mp4|aac|m4a|mpeg|mp3|wav|webm/i.test(type) ? 'probably' : ''; }
    }

    const registeredFamilies = new Set<string>(['system-ui', 'sans-serif', 'serif', 'monospace']);
    const normalizeFontFamily = (name: string) =>
      name.trim().replace(/^["']|["']$/g, '');

    const NativeFontFace = g.FontFace;
    const resolveFontSourceBytes = (source: string): ArrayBuffer | null => {
      const trimmed = String(source).trim();
      const urlMatch = /^url\(\s*["']?([^"')]+)["']?\s*\)$/i.exec(trimmed);
      const rel = urlMatch ? urlMatch[1] : trimmed;
      const asset = vfs.readAssetBytes(rel);
      if (!asset) return null;
      return asset.bytes.buffer.slice(
        asset.bytes.byteOffset,
        asset.bytes.byteOffset + asset.bytes.byteLength,
      ) as ArrayBuffer;
    };

    class ShimFontFace {
      family: string;
      status: 'unloaded' | 'loading' | 'loaded' | 'error' = 'unloaded';
      loaded: Promise<any>;
      private _native: any = null;

      constructor(family: string, source: string | ArrayBuffer | ArrayBufferView, descriptors?: any) {
        this.family = normalizeFontFamily(String(family));
        let buf: ArrayBuffer | null = null;
        if (typeof source === 'string') {
          buf = resolveFontSourceBytes(source);
          if (!buf) {
            self.runLog?.(`[WARN] Missing font ${this.family}, using fallback: ${source.slice(0, 160)}`);
          }
        } else if (source instanceof ArrayBuffer) {
          buf = source;
        } else if (ArrayBuffer.isView(source)) {
          buf = source.buffer.slice(source.byteOffset, source.byteOffset + source.byteLength) as ArrayBuffer;
        }

        if (buf && typeof NativeFontFace === 'function') {
          try {
            this._native = new NativeFontFace(this.family, buf, descriptors);
            this.status = 'loaded';
          } catch (err) {
            // e.g. unsupported WOFF container — keep shim loaded so game boots with fallback font
            self.runLog?.(`[WARN] Native FontFace(${this.family}) failed, using fallback: ${String(err)}`);
            this._native = null;
            this.status = 'loaded';
          }
        } else {
          this.status = 'loaded';
        }
        this.loaded = Promise.resolve(this._native ?? this);
      }

      async load(): Promise<any> {
        this.status = 'loaded';
        return this._native ?? this;
      }

      unwrapNative(): any {
        return this._native;
      }
    }

    g.FontFace = ShimFontFace;

    const baseFontSet = g.fonts;
    const fallbackFonts = new Set<any>();
    const fontSet = baseFontSet ?? {
      status: 'loaded',
      ready: null as any,
      add(face: any) {
        fallbackFonts.add(face);
        return fontSet;
      },
      has(face: any) {
        return fallbackFonts.has(face);
      },
      delete(face: any) {
        return fallbackFonts.delete(face);
      },
      clear() {
        fallbackFonts.clear();
      },
      forEach(cb: any, thisArg?: any) {
        fallbackFonts.forEach((f) => cb.call(thisArg, f, f, fontSet));
      },
      [Symbol.iterator]() {
        return fallbackFonts[Symbol.iterator]();
      },
    };
    if (!baseFontSet) {
      fontSet.ready = Promise.resolve(fontSet);
    }

    const origAddFont = typeof fontSet.add === 'function' ? fontSet.add.bind(fontSet) : null;
    for (const key of ['delete', 'clear'] as const) {
      const original = fontSet[key];
      if (typeof original !== 'function' || Object.getOwnPropertyDescriptor(fontSet, key)?.writable === false) continue;
      fontSet[key] = function (this: unknown) {
        self.onFontsChanged?.();
        return original.apply(this, arguments);
      };
    }
    fontSet.add = (face: any) => {
      self.onFontsChanged?.();
      if (face?.family) {
        registeredFamilies.add(normalizeFontFamily(String(face.family)));
      }
      const target = typeof face?.unwrapNative === 'function' ? face.unwrapNative() : face;
      if (target && origAddFont) {
        try {
          origAddFont(target);
        } catch {
          // ignore if native FontFaceSet rejects non-native fallback object
        }
      }
      return fontSet;
    };
    // nx.js FontFaceSet.prototype.check throws "Method not implemented."
    fontSet.check = (fontStr: string): boolean => {
      const m = /["']([^"']+)["']|([^\s,]+)\s*$/.exec(String(fontStr ?? ''));
      const fam = normalizeFontFamily(m?.[1] ?? m?.[2] ?? '');
      if (!fam) return true;
      if (registeredFamilies.has(fam)) return true;
      for (const f of fontSet) {
        if (normalizeFontFamily(String(f?.family ?? '')) === fam) return true;
      }
      return false;
    };
    if (!fontSet.ready) {
      fontSet.ready = Promise.resolve(fontSet);
    }

    const registerFontFaceCss = (cssText: string, baseDir = '') => {
      const blockRegex = /@font-face\s*\{([^}]*)\}/gi;
      let bm: RegExpExecArray | null;
      while ((bm = blockRegex.exec(cssText)) !== null) {
        const bodyCss = bm[1];
        const famMatch = /font-family\s*:\s*([^;]+)/i.exec(bodyCss);
        const urlMatch = /src\s*:[^;]*url\(\s*["']?([^"')]+)["']?\s*\)/i.exec(bodyCss);
        if (!famMatch) continue;
        const family = normalizeFontFamily(famMatch[1].split(',')[0]);
        if (!family) continue;
        if (urlMatch) {
          const rawUrl = urlMatch[1].trim();
          const joined =
            baseDir && !rawUrl.startsWith('/') && !rawUrl.includes(':')
              ? `${baseDir.replace(/\/+$/, '')}/${rawUrl}`
              : rawUrl;
          try {
            const face = new ShimFontFace(family, `url(${joined})`);
            if (face.status === 'loaded') {
              fontSet.add(face);
              continue;
            }
          } catch {
            // fall through to fallback registration
          }
        }
        registeredFamilies.add(family);
      }
    };
    (this as any)._registerFontFaceCss = registerFontFaceCss;

    class ShimStyleElement extends ShimElement {
      type = 'text/css';
      sheet = {
        cssRules: [] as string[],
        insertRule: (rule: string, index = 0) => {
          this.sheet.cssRules.splice(index, 0, rule);
          registerFontFaceCss(rule);
          return index;
        },
      };
      constructor() {
        super('STYLE');
      }
    }

    class ShimDocument extends ShimElement {
      readonly body: ShimElement;
      readonly head: ShimElement;
      readonly documentElement: ShimElement;
      readonly fonts = fontSet;
      activeElement: ShimElement | null = null;
      readyState = 'loading';
      fullscreenElement: ShimElement | null = null;
      get fullScreenElement() { return this.fullscreenElement; }
      get webkitFullscreenElement() { return this.fullscreenElement; }
      get msFullscreenElement() { return this.fullscreenElement; }
      get mozFullScreen() { return !!this.fullscreenElement; }
      setFullscreen(element: ShimElement | null) {
        if (this.fullscreenElement === element) return;
        this.fullscreenElement = element;
        this.dispatchEvent({ type: 'fullscreenchange' });
      }
      exitFullscreen() { this.setFullscreen(null); return Promise.resolve(); }
      cancelFullScreen() { return this.exitFullscreen(); }
      webkitCancelFullScreen() { return this.exitFullscreen(); }
      webkitExitFullscreen() { return this.exitFullscreen(); }
      mozCancelFullScreen() { return this.exitFullscreen(); }
      msExitFullscreen() { return this.exitFullscreen(); }
      get scripts() { return this.getElementsByTagName('script'); }
      createElementNS(_namespace: string | null, name: string) { return this.createElement(name); }
      readonly visibilityState = 'visible';
      readonly hidden = false;
      currentScript: ShimElement | null = null;
      readonly implementation = {
        createHTMLDocument: (title = ''): ShimDocument => new ShimDocument(title, null),
      };

      constructor(public title: string, public readonly defaultView: typeof g | null) {
        super('#document', 9);
        this.ownerDocument = null;
        this.documentElement = this.appendChild(this.createElement('html'));
        this.documentElement.clientWidth = scr?.width ?? 1280;
        this.documentElement.clientHeight = scr?.height ?? 720;
        this.head = this.documentElement.appendChild(this.createElement('head'));
        this.body = this.documentElement.appendChild(this.createElement('body'));
        this.activeElement = this.body;
      }
      get location() { return this.defaultView?.location ?? null; }
      hasFocus() { return this.defaultView !== null; }
      private own(node: ShimElement): ShimElement {
        node.ownerDocument = this;
        return node;
      }
      createElement(tag: string): ShimElement {
        const t = tag.toLowerCase();
        switch (t) {
          case 'canvas': return this.own(new ShimCanvas());
          case 'img': return this.own(new ShimImage());
          case 'video': return this.own(new ShimVideoElement());
          case 'audio': return this.own(new ShimAudioElement());
          case 'style': return this.own(new ShimStyleElement());
          case 'form': return this.own(new ShimFormElement(t));
          case 'button': return this.own(new ShimButtonElement(t));
          case 'input': case 'textarea': return this.own(new ShimInputElement(t));
          default: return this.own(new ShimElement(t));
        }
      }
      createTextNode(text: string): ShimElement {
        const node = this.own(new ShimElement('#text', 3));
        node.textContent = String(text ?? '');
        return node;
      }
      createComment(text: string): ShimElement {
        const node = this.own(new ShimElement('#comment', 8));
        node.textContent = String(text ?? '');
        return node;
      }
      createDocumentFragment(): ShimElement {
        return this.own(new ShimElement('#document-fragment', 11));
      }
    }
    mainDocument = new ShimDocument(manifest.game.title, g);
    g.document = mainDocument;
    g.Document = ShimDocument;
    g.window = g;
    g.top = g;
    g.parent = g;
    g.getComputedStyle ??= (element: ShimElement) => ({
      ...element.style,
      getPropertyValue: (name: string) => String(element.style[name.replace(/-([a-z])/g, (_, c) => c.toUpperCase())] ?? ''),
    });
    g.self = g;
    const windowTarget = new ShimEventTarget();
    // nx.js has no DOM parent chain. Route only game pointer listeners to
    // the shim, leaving lifecycle, keyboard and native screen events intact.
    for (const method of ['addEventListener', 'removeEventListener', 'dispatchEvent'] as const) {
      const original = g[method] && Object.hasOwn(g[method], '__nxrpgOriginal') ? g[method].__nxrpgOriginal : g[method];
      const route = function (first: any, ...args: any[]) {
        const type = method === 'dispatchEvent' ? first.type : first;
        if (!original || pointerType.test(type)) return (windowTarget[method] as any)(first, ...args);
        return original.call(g, first, ...args);
      };
      Object.assign(route, { __nxrpgOriginal: original });
      g[method] = route;
    }
    if (!g.history) {
      g.history = {
        length: 1,
        state: null,
        pushState: () => {},
        replaceState: () => {},
        back: () => {},
        forward: () => {},
        go: () => {},
      };
    }
    if (!g.navigator) {
      g.navigator = {
        userAgent: 'nx.js/Horizon',
        platform: 'Horizon arm64',
        language: 'en-US',
        getGamepads: () => [],
      };
    }
    if (!g.webkitAudioContext && typeof g.AudioContext === 'function') {
      g.webkitAudioContext = g.AudioContext;
    }
    // nx.js exposes WebGL2RenderingContext (which has all WebGL1 constants/methods)
    // without defining WebGLRenderingContext; PixiJS v4/v5 check window.WebGLRenderingContext
    // and reference WebGLRenderingContext.SCISSOR_TEST / STENCIL_TEST directly.
    if (!g.WebGLRenderingContext && g.WebGL2RenderingContext) {
      g.WebGLRenderingContext = g.WebGL2RenderingContext;
    }
    // nx.js AudioContext implements createStereoPanner() but throws "Method not implemented."
    // for createPanner(); RPG Maker MV/MZ WebAudio._createNodes() calls createPanner() + setPosition().
    for (const Ctor of [g.AudioContext, g.BaseAudioContext]) {
      const proto = Ctor?.prototype;
      if (proto && typeof proto.createStereoPanner === 'function' && !proto.__nxrpgPannerShimmed) {
        const origCreatePanner = typeof proto.createPanner === 'function' ? proto.createPanner : null;
        proto.createPanner = function () {
          if (origCreatePanner) {
            try {
              return origCreatePanner.call(this);
            } catch {
              // Fall back to StereoPannerNode when native createPanner() is unimplemented.
            }
          }
          const panner = this.createStereoPanner();
          if (typeof panner.setPosition !== 'function') {
            panner.setPosition = (x: number, _y = 0, _z = 0) => {
              const clamped = Math.max(-1, Math.min(1, Number(x) || 0));
              if (panner.pan && typeof panner.pan.value === 'number') {
                panner.pan.value = clamped;
              }
            };
          }
          if (typeof panner.setOrientation !== 'function') {
            panner.setOrientation = () => {};
          }
          panner.panningModel ??= 'equalpower';
          panner.distanceModel ??= 'inverse';
          panner.refDistance ??= 1;
          panner.maxDistance ??= 10000;
          panner.rolloffFactor ??= 1;
          panner.coneInnerAngle ??= 360;
          panner.coneOuterAngle ??= 360;
          panner.coneOuterGain ??= 0;
          return panner;
        };
        proto.__nxrpgPannerShimmed = true;
      }
    }
    // RPG Maker MZ loads js/libs/vorbisdecoder.js which unconditionally constructs `new Worker(...)`
    // even when AudioContext.decodeAudioData + Audio.canPlayType('audio/ogg; codecs="vorbis"') work natively.
    if (typeof g.Worker === 'undefined') {
      g.Worker = class ShimWorker extends ShimEventTarget {
        onmessage: ((ev?: any) => void) | null = null;
        onerror: ((ev?: any) => void) | null = null;
        constructor(_scriptUrl?: string) {
          super();
        }
        postMessage(_msg: unknown): void {}
        terminate(): void {}
      };
    }
    // RPG Maker MZ SceneManager.checkBrowser() checks Utils.canUseIndexedDB() even when
    // StorageManager.isLocalMode() (NW.js fs) handles all saves on Switch.
    if (typeof g.indexedDB === 'undefined') {
      g.indexedDB = {
        open: () => {
          const req: any = {
            result: null,
            error: null,
            onsuccess: null,
            onerror: null,
            onupgradeneeded: null,
            addEventListener: () => {},
            removeEventListener: () => {},
          };
          queueMicrotask(() => {
            req.error = new Error('IndexedDB is disabled in Switch local fs mode');
            req.onerror?.({
              target: req,
              preventDefault: () => {},
              stopPropagation: () => {},
            });
          });
          return req;
        },
        deleteDatabase: () => ({ onsuccess: null, onerror: null }),
      };
    }
    g.Image = ShimImage;
    g.HTMLCanvasElement = ShimCanvas;
    g.HTMLImageElement = ShimImage;
    g.HTMLMediaElement = ShimMediaElement;
    // Recorder plugins probe codecs at boot, even when capture is never used.
    if (g.MediaRecorder == null) {
      g.MediaRecorder = class MediaRecorder {
        static isTypeSupported(_mime: string): boolean { return false; }
        constructor() {
          const error = new Error('Media recording is unavailable');
          error.name = 'NotSupportedError';
          throw error;
        }
      };
    }
    g.HTMLVideoElement = ShimVideoElement;
    g.HTMLAudioElement = ShimAudioElement;
    g.Element = g.Element ?? ShimElement;
    g.HTMLInputElement = ShimInputElement;
    g.HTMLButtonElement = ShimButtonElement;
    g.HTMLFormElement = ShimFormElement;
    g.HTMLElement = g.HTMLElement ?? ShimElement;
    g.Node = g.Node ?? ShimElement;
    g.innerWidth = scr?.width ?? 1280;
    g.innerHeight = scr?.height ?? 720;
    g.outerWidth = g.outerWidth ?? g.innerWidth;
    g.outerHeight = g.outerHeight ?? g.innerHeight;
    g.screenX = g.screenX ?? 0;
    g.screenY = g.screenY ?? 0;
    g.devicePixelRatio = 1;
    g.scrollTo = g.scrollTo ?? (() => {});
    g.moveBy = g.moveBy ?? (() => {});
    g.resizeBy = g.resizeBy ?? (() => {});
    g.focus = g.focus ?? (() => {});
    if (typeof g.requestAnimationFrame !== 'function') {
      g.requestAnimationFrame = (cb: (t: number) => void) => setTimeout(() => cb(Date.now()), 16);
      g.cancelAnimationFrame = (id: number) => clearTimeout(id);
    }
    if (typeof g.alert !== 'function') {
      g.alert = (msg?: unknown) => {
        self.runLog?.(`[WARN] window.alert: ${String(msg ?? '')}`);
      };
    }
  }

  async evaluateIndexHtmlScripts(indexHtmlPath: string, beforeLoad?: () => void): Promise<void> {
    const asset = this.vfs.readAssetBytes(indexHtmlPath);
    if (!asset) {
      throw new Error(`Missing ${indexHtmlPath} in contentRoot`);
    }
    const html = new TextDecoder().decode(asset.bytes);
    const g = globalThis as any;

    // Load CSS stylesheets (e.g., fonts/gamefont.css) so @font-face GameFont is ready
    const linkRegex = /<link\b[^>]*\bhref\s*=\s*["']([^"']+\.css(?:\?[^"']*)?)["'][^>]*>/gi;
    let linkMatch: RegExpExecArray | null;
    while ((linkMatch = linkRegex.exec(html)) !== null) {
      const cssRel = linkMatch[1];
      const cssAsset = this.vfs.readAssetBytes(cssRel);
      if (cssAsset && typeof (this as any)._registerFontFaceCss === 'function') {
        const clean = cssRel.split(/[?#]/)[0];
        const slash = clean.lastIndexOf('/');
        const baseDir = slash >= 0 ? clean.slice(0, slash) : '';
        (this as any)._registerFontFaceCss(new TextDecoder().decode(cssAsset.bytes), baseDir);
      }
    }

    const scriptRegex = /<script\b[^>]*\bsrc\s*=\s*["']([^"']+)["'][^>]*>/gi;
    const scripts: string[] = [];
    let match: RegExpExecArray | null;
    while ((match = scriptRegex.exec(html)) !== null) {
      scripts.push(match[1]);
    }
    if (scripts.length === 0) {
      // Standard RPG Maker MV/MZ script order fallback
      scripts.push('js/main.js');
    }

    this.evaluatingStartup = true;
    for (const scriptRel of scripts) {
      if (this.startupTimeout) throw this.startupTimeout;
      const scriptAsset = this.vfs.readAssetBytes(scriptRel);
      if (!scriptAsset) {
        throw new Error(`Missing script referenced by index.html: ${scriptRel}`);
      }
      if (g.document) {
        const scriptEl = g.document.createElement('script');
        scriptEl._nxrpgStaticScript = true;
        scriptEl.src = scriptRel;
        g.document.head?.appendChild(scriptEl);
        g.document.currentScript = scriptEl;
      }
      const code = new TextDecoder().decode(scriptAsset.bytes);
      try {
        const repaired = normalizeStructDividers(g.PluginManager, scriptRel, code);
        if (repaired) this.runLog?.(`[INFO] normalized struct dividers=${repaired} plugin=${scriptRel}`);
        const evalFn = (this as any)._evalClassicScript as ((c: string) => void) | undefined;
        if (evalFn) {
          evalFn(code);
        } else {
          (0, eval)(code);
        }
      } catch (err) {
        this.runLog?.(`[ERROR] Script execution failed: ${scriptRel} (${String(err)})`);
        throw err;
      } finally {
        if (g.document) g.document.currentScript = null;
      }
      if (/(?:^|\/)rpg_core\.js$/i.test(scriptRel)) this.onMvCoreReady?.();
      if (/(?:^|\/)rpg_windows\.js$/i.test(scriptRel)) this.onMvWindowsReady?.();
      // Dynamic scripts with async=false must run before the page load handler.
      await new Promise<void>((resolve) => queueMicrotask(resolve));
    }
    // Drain multi-wave dynamic scripts (e.g. MZ main.js -> scriptUrls -> PluginManager.setup)
    // before wrapping SceneManager and firing DOMContentLoaded / window.load.
    let guard = 0;
    while (this.pendingDynamicScripts > 0 && guard++ < 512) {
      await new Promise<void>((resolve) => queueMicrotask(resolve));
    }
    this.evaluatingStartup = false;
    if (this.startupTimeout) throw this.startupTimeout;
    // MV's error screen can itself fail before Graphics has created its canvas.
    // Log the original exception into the run log BEFORE its handler attempts
    // to render it (V8 console output does not reliably reach the log file).
    const describeErr = (err: unknown): string => {
      if (err instanceof Error) return `${err.name}: ${err.message}\n${err.stack ?? ''}`;
      return String(err);
    };
    // MV catches save failures internally and rolls back the slot. Record
    // only the stage and error class, never the payload or a player's text.
    const dataManager = g.DataManager;
    const save = dataManager?.saveGameWithoutRescue;
    if (typeof save === 'function' && Object.getOwnPropertyDescriptor(dataManager, 'saveGameWithoutRescue')?.writable) {
      const log = this.runLog;
      let remaining = 8;
      dataManager.saveGameWithoutRescue = function (this: unknown) {
        try { return save.apply(this, arguments); }
        catch (err) {
          try {
            if (remaining-- > 0) {
              const method = err instanceof TypeError ? err.message.match(/([\w$]+) is not a function/)?.[1] : '';
              log?.(`[ERROR] saveGameWithoutRescue ${err instanceof Error ? err.name : 'failure'} missing=${method || '-'}`);
            }
          } catch { /* logging must not interfere with game rollback */ }
          throw err;
        }
      };
    }
    const sceneManager = g.SceneManager;
    if (sceneManager && typeof sceneManager.catchException === 'function') {
      const self = this;
      const originalCatchException = sceneManager.catchException;
      sceneManager.catchException = function (error: unknown) {
        self.sceneError = error instanceof Error ? `${error.name}: ${error.message}` : String(error);
        try { self.runLog?.(`[ERROR] SceneManager exception: ${describeErr(error)}`); }
        catch { /* never break the error path */ }
        console.error('[nx.rpg] SceneManager exception:', error);
        return originalCatchException.call(this, error);
      };
    }
    // Surface unhandled promise rejections too (MV/MZ async plugin failures).
    if (typeof g.addEventListener === 'function') {
      g.addEventListener('unhandledrejection', (ev: any) => {
        const reason = ev?.reason ?? ev?.detail?.reason ?? ev;
        try { this.runLog?.(`[ERROR] Unhandled rejection: ${describeErr(reason)}`); }
        catch { /* ignore */ }
        console.error('[nx.rpg] Unhandled rejection:', reason);
      });
    }
    this.runLog?.(`[INFO] dispatching page load pendingScripts=${this.pendingDynamicScripts}`);
    beforeLoad?.();
    if (g.document && typeof g.document.dispatchEvent === 'function') {
      g.document.readyState = 'interactive';
      g.document.dispatchEvent({ type: 'readystatechange' });
      g.document.dispatchEvent({ type: 'DOMContentLoaded' });
      g.document.readyState = 'complete';
      g.document.dispatchEvent({ type: 'readystatechange' });
    }
    if (typeof g.onload === 'function') {
      g.onload();
    }
    if (typeof g.dispatchEvent === 'function') {
      g.dispatchEvent({ type: 'load' });
    }
    this.runLog?.('[INFO] page load handlers returned');
  }
}
