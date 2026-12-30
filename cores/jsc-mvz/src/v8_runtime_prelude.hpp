#pragma once

namespace nxrpg::jsc_mvz {

// Minimal offline WebGame runtime prelude injected into globalThis before romfs:/main.js (shim/).
// Deliberately omits remote networking, TLS, WebSockets, and Switch NAND account storage.
inline constexpr const char* kWebGameRuntimePrelude = R"JS(
(function (g) {
  'use strict';

  // --- Event & EventTarget ---
  class Event {
    constructor(type, init = {}) {
      this.type = String(type);
      this.bubbles = !!init.bubbles;
      this.cancelable = !!init.cancelable;
      this.defaultPrevented = false;
      this.cancelBubble = false;
      this.target = null;
      this.currentTarget = null;
      this.timeStamp = g.__nx_now_ms();
    }
    preventDefault() { if (this.cancelable) this.defaultPrevented = true; }
    stopPropagation() { this.cancelBubble = true; }
    stopImmediatePropagation() { this.cancelBubble = true; }
  }
  g.Event = Event;

  class EventTarget {
    constructor() { this.__et = new Map(); }
    addEventListener(type, fn, opts) {
      if (!fn) return;
      const t = String(type);
      let list = this.__et.get(t);
      if (!list) { list = []; this.__et.set(t, list); }
      const once = !!(opts && typeof opts === 'object' && opts.once);
      if (!list.some(l => l.fn === fn)) list.push({ fn, once });
    }
    removeEventListener(type, fn) {
      const list = this.__et.get(String(type));
      if (!list) return;
      const idx = list.findIndex(l => l.fn === fn);
      if (idx >= 0) list.splice(idx, 1);
    }
    dispatchEvent(ev) {
      if (!ev || !ev.type) return true;
      const list = this.__et.get(ev.type);
      if (!list) return !ev.defaultPrevented;
      try { if (!ev.target) ev.target = this; ev.currentTarget = this; } catch {}
      for (const item of list.slice()) {
        if (item.once) this.removeEventListener(ev.type, item.fn);
        if (typeof item.fn === 'function') item.fn.call(this, ev);
        else if (typeof item.fn?.handleEvent === 'function') item.fn.handleEvent(ev);
      }
      return !ev.defaultPrevented;
    }
  }
  g.EventTarget = EventTarget;

  const rootTarget = new EventTarget();
  g.addEventListener = rootTarget.addEventListener.bind(rootTarget);
  g.removeEventListener = rootTarget.removeEventListener.bind(rootTarget);
  g.dispatchEvent = rootTarget.dispatchEvent.bind(rootTarget);

  // --- performance & console ---
  g.performance = { now: () => g.__nx_now_ms() };
  if (typeof g.DOMException !== 'function') {
    class DOMException extends Error {
      constructor(message = '', name = 'Error') {
        super(String(message));
        this.name = String(name);
      }
    }
    g.DOMException = DOMException;
  }
  if (!g.crypto) {
    g.crypto = {
      getRandomValues(arr) {
        if (!ArrayBuffer.isView(arr)) return arr;
        const u8 = new Uint8Array(arr.buffer, arr.byteOffset, arr.byteLength);
        for (let i = 0; i < u8.length; i++) u8[i] = (Math.random() * 256) | 0;
        return arr;
      },
    };
  }
  const fmt = (args) => args.map(a => {
    if (typeof a === 'string') return a;
    if (a instanceof Error) return a.stack || a.message;
    try { return JSON.stringify(a); } catch { return String(a); }
  }).join(' ');
  g.console = {
    log: (...a) => g.__nx_log(0, fmt(a)),
    info: (...a) => g.__nx_log(0, fmt(a)),
    debug: (...a) => g.__nx_log(0, fmt(a)),
    warn: (...a) => g.__nx_log(1, fmt(a)),
    error: (...a) => g.__nx_log(2, fmt(a)),
  };
  if (typeof g.queueMicrotask !== 'function') {
    g.queueMicrotask = (cb) => Promise.resolve().then(cb);
  }

  // --- TextEncoder / TextDecoder ---
  class TextEncoder {
    constructor() { this.encoding = 'utf-8'; }
    encode(str = '') { return g.__nx_utf8_encode(String(str)); }
    encodeInto(str, dest) {
      const src = this.encode(str);
      const n = Math.min(src.length, dest.length);
      dest.set(src.subarray(0, n));
      return { read: n, written: n };
    }
  }
  class TextDecoder {
    constructor(label = 'utf-8', opts = {}) {
      this.encoding = String(label || 'utf-8').toLowerCase();
      this.ignoreBOM = !!opts.ignoreBOM;
    }
    decode(input) {
      if (!input) return '';
      let u8;
      if (input instanceof Uint8Array) u8 = input;
      else if (ArrayBuffer.isView(input)) u8 = new Uint8Array(input.buffer, input.byteOffset, input.byteLength);
      else if (input instanceof ArrayBuffer) u8 = new Uint8Array(input);
      else return String(input);
      let s = g.__nx_utf8_decode(u8);
      if (!this.ignoreBOM && s.charCodeAt(0) === 0xFEFF) s = s.slice(1);
      return s;
    }
  }
  g.TextEncoder = TextEncoder;
  g.TextDecoder = TextDecoder;

  // --- Base64 (atob / btoa) ---
  const B64 = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
  const B64_REV = new Int16Array(128).fill(-1);
  for (let i = 0; i < B64.length; i++) B64_REV[B64.charCodeAt(i)] = i;
  g.btoa = (bin) => {
    const s = String(bin);
    let out = '';
    for (let i = 0; i < s.length; i += 3) {
      const a = s.charCodeAt(i) & 0xff;
      const b = i + 1 < s.length ? s.charCodeAt(i + 1) & 0xff : 0;
      const c = i + 2 < s.length ? s.charCodeAt(i + 2) & 0xff : 0;
      const tri = (a << 16) | (b << 8) | c;
      out += B64[(tri >> 18) & 63] + B64[(tri >> 12) & 63] +
             (i + 1 < s.length ? B64[(tri >> 6) & 63] : '=') +
             (i + 2 < s.length ? B64[tri & 63] : '=');
    }
    return out;
  };
  g.atob = (b64) => {
    const s = String(b64).replace(/\s+/g, '');
    let out = '';
    for (let i = 0; i < s.length; i += 4) {
      const c0 = B64_REV[s.charCodeAt(i) & 127];
      const c1 = B64_REV[s.charCodeAt(i + 1) & 127];
      const c2 = s[i + 2] === '=' ? -1 : B64_REV[s.charCodeAt(i + 2) & 127];
      const c3 = s[i + 3] === '=' ? -1 : B64_REV[s.charCodeAt(i + 3) & 127];
      out += String.fromCharCode((c0 << 2) | (c1 >> 4));
      if (c2 >= 0) out += String.fromCharCode(((c1 & 15) << 4) | (c2 >> 2));
      if (c3 >= 0) out += String.fromCharCode(((c2 & 3) << 6) | c3);
    }
    return out;
  };

  // --- Blob & URL (offline in-memory registry) ---
  class Blob {
    constructor(parts = [], opts = {}) {
      this.type = String(opts.type || '');
      const chunks = [];
      let total = 0;
      const enc = new TextEncoder();
      for (const p of parts) {
        let u8;
        if (p instanceof Uint8Array) u8 = p;
        else if (ArrayBuffer.isView(p)) u8 = new Uint8Array(p.buffer, p.byteOffset, p.byteLength);
        else if (p instanceof ArrayBuffer) u8 = new Uint8Array(p);
        else if (p instanceof Blob) u8 = p.__bytes;
        else u8 = enc.encode(String(p));
        chunks.push(u8);
        total += u8.byteLength;
      }
      const merged = new Uint8Array(total);
      let off = 0;
      for (const c of chunks) { merged.set(c, off); off += c.byteLength; }
      this.__bytes = merged;
      this.size = total;
    }
    async arrayBuffer() { return this.__bytes.slice().buffer; }
    async text() { return new TextDecoder().decode(this.__bytes); }
    slice(start = 0, end = this.size, type = '') {
      return new Blob([this.__bytes.slice(start, end)], { type });
    }
  }
  g.Blob = Blob;

  const blobStore = new Map();
  let nextBlobId = 1;
  class URL {
    constructor(url, base) {
      const s = String(url);
      this.href = base && !/^[a-z]+:/i.test(s) ? String(base).replace(/\/[^/]*$/, '/') + s : s;
      this.protocol = (this.href.match(/^([a-z]+:)/i) || ['', 'app:'])[1];
      this.pathname = this.href.replace(/^[a-z]+:\/\/[^/]*/i, '') || '/';
      this.search = '';
      this.hash = '';
      this.origin = 'app://nx.rpg';
    }
    toString() { return this.href; }
    static createObjectURL(blob) {
      const id = 'blob:nxrpg/' + (nextBlobId++);
      if (blob instanceof Blob) blobStore.set(id, blob.__bytes);
      return id;
    }
    static revokeObjectURL(url) { blobStore.delete(String(url)); }
  }
  g.URL = URL;

  class Headers {
    constructor(init) {
      this._m = new Map();
      if (init && typeof init === 'object') {
        for (const [k, v] of Object.entries(init)) this._m.set(k.toLowerCase(), String(v));
      }
    }
    get(k) { return this._m.get(String(k).toLowerCase()) ?? null; }
    set(k, v) { this._m.set(String(k).toLowerCase(), String(v)); }
    has(k) { return this._m.has(String(k).toLowerCase()); }
  }
  class Response {
    constructor(body, init = {}) {
      this.status = init.status ?? 200;
      this.statusText = init.statusText ?? 'OK';
      this.ok = this.status >= 200 && this.status < 300;
      this.headers = new Headers(init.headers);
      if (body instanceof Uint8Array) this._u8 = body;
      else if (ArrayBuffer.isView(body)) this._u8 = new Uint8Array(body.buffer, body.byteOffset, body.byteLength);
      else if (body instanceof ArrayBuffer) this._u8 = new Uint8Array(body);
      else if (typeof body === 'string') this._u8 = new TextEncoder().encode(body);
      else this._u8 = new Uint8Array(0);
    }
    async arrayBuffer() { return this._u8.slice().buffer; }
    async text() { return new TextDecoder().decode(this._u8); }
    async json() { return JSON.parse(await this.text()); }
    async blob() { return new Blob([this._u8], { type: this.headers.get('content-type') || '' }); }
  }
  g.Headers = Headers;
  g.Response = Response;

  // --- Offline WebAssembly streaming polyfill (required by RPG Maker MZ effekseer.wasm) ---
  if (typeof g.WebAssembly === 'object' && g.WebAssembly) {
    if (typeof g.WebAssembly.compileStreaming !== 'function') {
      g.WebAssembly.compileStreaming = async (source) => {
        const resp = await source;
        const buf = await resp.arrayBuffer();
        return g.WebAssembly.compile(buf);
      };
    }
    if (typeof g.WebAssembly.instantiateStreaming !== 'function') {
      g.WebAssembly.instantiateStreaming = async (source, imports) => {
        const resp = await source;
        const buf = await resp.arrayBuffer();
        return g.WebAssembly.instantiate(buf, imports);
      };
    }
  }

  // --- Timers & requestAnimationFrame ---
  let nextTimerId = 1;
  const timers = new Map();
  let nextRafId = 1;
  let rafQueue = new Map();

  g.setTimeout = (fn, delay = 0, ...args) => {
    const id = nextTimerId++;
    timers.set(id, { fn, args, due: g.__nx_now_ms() + Math.max(0, Number(delay) || 0), interval: -1 });
    return id;
  };
  g.clearTimeout = (id) => { timers.delete(id); };
  g.setInterval = (fn, delay = 0, ...args) => {
    const id = nextTimerId++;
    const ms = Math.max(4, Number(delay) || 0);
    timers.set(id, { fn, args, due: g.__nx_now_ms() + ms, interval: ms });
    return id;
  };
  g.clearInterval = (id) => { timers.delete(id); };
  g.requestAnimationFrame = (cb) => {
    const id = nextRafId++;
    rafQueue.set(id, cb);
    return id;
  };
  g.cancelAnimationFrame = (id) => { rafQueue.delete(id); };

  // --- Gamepad & Touch (from pure libnx input) ---
  const padButtons = Array.from({ length: 16 }, () => ({ pressed: false, touched: false, value: 0 }));
  const padAxes = [0, 0, 0, 0];
  const primaryPad = {
    id: 'Nintendo Switch Controller',
    index: 0,
    connected: true,
    mapping: 'standard',
    buttons: padButtons,
    axes: padAxes,
    timestamp: 0,
  };
  g.navigator = {
    userAgent: 'Mozilla/5.0 (Nintendo Switch; jsc-mvz) AppleWebKit/537.36 Chrome/120.0.0.0 Safari/537.36',
    language: 'zh-CN',
    languages: ['zh-CN', 'ja-JP', 'en-US'],
    hardwareConcurrency: 3,
    getGamepads: () => [primaryPad, null, null, null],
  };

  // --- Native Image over Wuffs v0.4 + libwebp -> TLSF ---
  function decodeDataUrl(url) {
    const comma = url.indexOf(',');
    if (comma < 0) return null;
    const meta = url.slice(0, comma);
    const body = url.slice(comma + 1);
    const bin = /;base64/i.test(meta) ? g.atob(body) : decodeURIComponent(body);
    const u8 = new Uint8Array(bin.length);
    for (let i = 0; i < bin.length; i++) u8[i] = bin.charCodeAt(i);
    return u8.buffer;
  }

  class NativeImage extends EventTarget {
    constructor() {
      super();
      this.__imgId = 0;
      this.width = 0;
      this.height = 0;
      this.naturalWidth = 0;
      this.naturalHeight = 0;
      this.complete = false;
      this._src = '';
      this.onload = null;
      this.onerror = null;
    }
    get src() { return this._src; }
    set src(val) {
      this._src = String(val || '');
      this.complete = false;
      if (this.__imgId) { g.__nx_img_release(this.__imgId); this.__imgId = 0; }
      if (!this._src) return;
      let buf = null;
      if (this._src.startsWith('blob:')) {
        const u8 = blobStore.get(this._src);
        if (u8) buf = u8.slice().buffer;
      } else if (this._src.startsWith('data:')) {
        buf = decodeDataUrl(this._src);
      }
      if (!buf) {
        g.queueMicrotask(() => {
          const err = new Error('Image source missing: ' + this._src);
          this.onerror?.(err);
          this.dispatchEvent(new Event('error'));
        });
        return;
      }
      g.__nx_img_decode_async(buf).then((info) => {
        this.__imgId = info.id;
        g.__nx_img_bind_gc(this, info.id);
        this.width = this.naturalWidth = info.width;
        this.height = this.naturalHeight = info.height;
        this.complete = true;
        this.onload?.();
        this.dispatchEvent(new Event('load'));
      }, (err) => {
        this.onerror?.(err);
        this.dispatchEvent(new Event('error'));
      });
    }
    close() {
      if (this.__imgId) { g.__nx_img_release(this.__imgId); this.__imgId = 0; }
    }
    static nxrpgDecode(arrayBuffer) {
      return g.__nx_img_decode_async(arrayBuffer).then((info) => {
        const img = new NativeImage();
        img.__imgId = info.id;
        g.__nx_img_bind_gc(img, info.id);
        img.width = img.naturalWidth = info.width;
        img.height = img.naturalHeight = info.height;
        img.complete = true;
        return img;
      });
    }
    static nxrpgBlob(blobUrl) {
      const u8 = blobStore.get(String(blobUrl));
      if (!u8) return null;
      const copy = u8.slice().buffer;
      return () => NativeImage.nxrpgDecode(copy);
    }
  }
  g.Image = NativeImage;

  // --- Native CanvasGradient / CanvasRenderingContext2D / OffscreenCanvas ---
  class CanvasGradient {
    constructor(kind, params) {
      this.__kind = kind;
      this.__params = params;
      this.__stops = [];
    }
    addColorStop(offset, color) {
      this.__stops.push([Number(offset), String(color).trim()]);
    }
  }
  g.CanvasGradient = CanvasGradient;

  class CanvasRenderingContext2D {
    constructor(canvas) {
      this.canvas = canvas;
      this.fillStyle = '#000000';
      this.strokeStyle = '#000000';
      this.globalAlpha = 1.0;
      this.globalCompositeOperation = 'source-over';
      this.font = '10px sans-serif';
      this.textAlign = 'start';
      this.textBaseline = 'alphabetic';
      this.lineWidth = 1.0;
      this.lineCap = 'butt';
      this.lineJoin = 'miter';
      this.miterLimit = 10.0;
      this.shadowColor = 'rgba(0,0,0,0)';
      this.shadowBlur = 0;
      this.shadowOffsetX = 0;
      this.shadowOffsetY = 0;
      this.imageSmoothingEnabled = true;
      this._stateStack = [];
    }
    save() {
      this._stateStack.push({
        fillStyle: this.fillStyle, strokeStyle: this.strokeStyle,
        globalAlpha: this.globalAlpha, globalCompositeOperation: this.globalCompositeOperation,
        font: this.font, textAlign: this.textAlign, textBaseline: this.textBaseline,
        lineWidth: this.lineWidth, shadowColor: this.shadowColor, shadowBlur: this.shadowBlur,
      });
      g.__nx_c2d_save(this.canvas.__canvasId);
    }
    restore() {
      const s = this._stateStack.pop();
      if (s) Object.assign(this, s);
      g.__nx_c2d_restore(this.canvas.__canvasId);
    }
    translate(x, y) { g.__nx_c2d_translate(this.canvas.__canvasId, +x || 0, +y || 0); }
    scale(x, y) { g.__nx_c2d_scale(this.canvas.__canvasId, +x || 0, +y || 0); }
    rotate(rad) { g.__nx_c2d_rotate(this.canvas.__canvasId, +rad || 0); }
    transform(a, b, c, d, e, f) { g.__nx_c2d_transform(this.canvas.__canvasId, +a, +b, +c, +d, +e, +f, false); }
    setTransform(a, b, c, d, e, f) { g.__nx_c2d_transform(this.canvas.__canvasId, +a, +b, +c, +d, +e, +f, true); }
    resetTransform() { this.setTransform(1, 0, 0, 1, 0, 0); }
    clearRect(x, y, w, h) { g.__nx_c2d_clear_rect(this.canvas.__canvasId, +x || 0, +y || 0, +w || 0, +h || 0); }
    fillRect(x, y, w, h) {
      g.__nx_c2d_fill_rect(this.canvas.__canvasId, +x || 0, +y || 0, +w || 0, +h || 0,
        this.fillStyle, +this.globalAlpha, String(this.globalCompositeOperation));
    }
    strokeRect(x, y, w, h) {
      g.__nx_c2d_stroke_rect(this.canvas.__canvasId, +x || 0, +y || 0, +w || 0, +h || 0,
        this.strokeStyle, +this.lineWidth || 1, +this.globalAlpha, String(this.globalCompositeOperation));
    }
    beginPath() { g.__nx_c2d_path_op(this.canvas.__canvasId, 0, 0, 0, 0, 0, 0, 0); }
    closePath() { g.__nx_c2d_path_op(this.canvas.__canvasId, 1, 0, 0, 0, 0, 0, 0); }
    moveTo(x, y) { g.__nx_c2d_path_op(this.canvas.__canvasId, 2, +x || 0, +y || 0, 0, 0, 0, 0); }
    lineTo(x, y) { g.__nx_c2d_path_op(this.canvas.__canvasId, 3, +x || 0, +y || 0, 0, 0, 0, 0); }
    rect(x, y, w, h) { g.__nx_c2d_path_op(this.canvas.__canvasId, 4, +x || 0, +y || 0, +w || 0, +h || 0, 0, 0); }
    arc(x, y, r, sa, ea, ccw) { g.__nx_c2d_path_op(this.canvas.__canvasId, 5, +x || 0, +y || 0, +r || 0, +sa || 0, +ea || 0, ccw ? 1 : 0); }
    quadraticCurveTo(cx, cy, x, y) { g.__nx_c2d_path_op(this.canvas.__canvasId, 6, +cx || 0, +cy || 0, +x || 0, +y || 0, 0, 0); }
    bezierCurveTo(c1x, c1y, c2x, c2y, x, y) { g.__nx_c2d_path_op(this.canvas.__canvasId, 7, +c1x || 0, +c1y || 0, +c2x || 0, +c2y || 0, +x || 0, +y || 0); }
    fill() { g.__nx_c2d_fill_path(this.canvas.__canvasId, this.fillStyle, +this.globalAlpha, String(this.globalCompositeOperation)); }
    stroke() { g.__nx_c2d_stroke_path(this.canvas.__canvasId, this.strokeStyle, +this.lineWidth || 1, +this.globalAlpha, String(this.globalCompositeOperation)); }
    clip() { g.__nx_c2d_clip(this.canvas.__canvasId); }
    createLinearGradient(x0, y0, x1, y1) { return new CanvasGradient(1, [+x0, +y0, +x1, +y1]); }
    createRadialGradient(x0, y0, r0, x1, y1, r1) { return new CanvasGradient(2, [+x0, +y0, +r0, +x1, +y1, +r1]); }
    createPattern(src, rep) { return { __patternSrc: src, __rep: rep || 'repeat' }; }
    drawImage(src, a, b, c, d, e, f, h, i) {
      if (!src) return;
      const sw = src.width || src.naturalWidth || 0;
      const sh = src.height || src.naturalHeight || 0;
      if (!sw || !sh) return;
      let sx = 0, sy = 0, sW = sw, sH = sh, dx = 0, dy = 0, dW = sw, dH = sh;
      if (arguments.length === 3) { dx = +a; dy = +b; }
      else if (arguments.length === 5) { dx = +a; dy = +b; dW = +c; dH = +d; }
      else if (arguments.length >= 9) { sx = +a; sy = +b; sW = +c; sH = +d; dx = +e; dy = +f; dW = +h; dH = +i; }
      g.__nx_c2d_draw_image(this.canvas.__canvasId, src, sx, sy, sW, sH, dx, dy, dW, dH,
        +this.globalAlpha, String(this.globalCompositeOperation), this.imageSmoothingEnabled);
    }
    measureText(text) {
      return g.__nx_c2d_measure_text(String(text ?? ''), String(this.font));
    }
    fillText(text, x, y, maxWidth) {
      g.__nx_c2d_draw_text(this.canvas.__canvasId, String(text ?? ''), +x || 0, +y || 0,
        maxWidth === undefined ? 0 : +maxWidth, String(this.font),
        String(this.textAlign), String(this.textBaseline),
        this.fillStyle, '', 0, +this.globalAlpha);
    }
    strokeText(text, x, y, maxWidth) {
      g.__nx_c2d_draw_text(this.canvas.__canvasId, String(text ?? ''), +x || 0, +y || 0,
        maxWidth === undefined ? 0 : +maxWidth, String(this.font),
        String(this.textAlign), String(this.textBaseline),
        '', this.strokeStyle, +this.lineWidth || 1, +this.globalAlpha);
    }
    createImageData(w, h) {
      const W = Math.max(1, Math.floor(+w || 1));
      const H = Math.max(1, Math.floor(+h || 1));
      return { width: W, height: H, data: new Uint8ClampedArray(W * H * 4) };
    }
    getImageData(x, y, w, h) {
      return g.__nx_c2d_get_image_data(this.canvas.__canvasId, Math.floor(+x || 0), Math.floor(+y || 0),
        Math.floor(+w || 0), Math.floor(+h || 0));
    }
    putImageData(imgData, dx, dy) {
      if (!imgData || !imgData.data) return;
      g.__nx_c2d_put_image_data(this.canvas.__canvasId, imgData.data, imgData.width, imgData.height,
        Math.floor(+dx || 0), Math.floor(+dy || 0));
    }
  }
  g.CanvasRenderingContext2D = CanvasRenderingContext2D;

  class OffscreenCanvas {
    constructor(w = 300, h = 150) {
      this._w = Math.max(1, Math.floor(+w || 1));
      this._h = Math.max(1, Math.floor(+h || 1));
      this.__canvasId = g.__nx_c2d_create(this, this._w, this._h);
      this._ctx2d = null;
    }
    get width() { return this._w; }
    set width(v) {
      const nv = Math.max(1, Math.floor(+v || 1));
      if (nv !== this._w) {
        this._w = nv;
        g.__nx_c2d_resize(this.__canvasId, this._w, this._h);
      }
    }
    get height() { return this._h; }
    set height(v) {
      const nh = Math.max(1, Math.floor(+v || 1));
      if (nh !== this._h) {
        this._h = nh;
        g.__nx_c2d_resize(this.__canvasId, this._w, this._h);
      }
    }
    getContext(type) {
      if (String(type).toLowerCase() === '2d') {
        if (!this._ctx2d) this._ctx2d = new CanvasRenderingContext2D(this);
        return this._ctx2d;
      }
      return null;
    }
    toDataURL(type = 'image/png') {
      if (String(type || 'image/png').toLowerCase() === 'image/png' && typeof g.__nx_c2d_to_data_url === 'function') {
        return g.__nx_c2d_to_data_url(this.__canvasId) || 'data:,';
      }
      return 'data:,';
    }
  }
  g.OffscreenCanvas = OffscreenCanvas;

  // --- Native FontFace ---
  class NativeFontFace {
    constructor(family, source) {
      this.family = String(family);
      this.status = 'loaded';
      if (source instanceof ArrayBuffer && source.byteLength > 0) {
        g.Switch.addGameFontFallback(this.family, source, false);
      }
      this.loaded = Promise.resolve(this);
    }
    async load() { return this; }
  }
  g.FontFace = NativeFontFace;

  // --- Screen (1280x720) with WebGL2 / 2D single context ---
  class ScreenTarget extends EventTarget {
    constructor() {
      super();
      this.width = 1280;
      this.height = 720;
      this._gl = null;
      this._c2d = null;
    }
    getContext(type) {
      const t = String(type).toLowerCase();
      if (t === 'webgl2' || t === 'webgl' || t === 'experimental-webgl') {
        if (!this._gl) this._gl = g.__nx_create_webgl2();
        return this._gl;
      }
      if (t === '2d') {
        if (!this._c2d) {
          const backing = new OffscreenCanvas(this.width, this.height);
          g.__nx_set_screen_canvas(backing.__canvasId);
          this._c2d = backing.getContext('2d');
        }
        return this._c2d;
      }
      return null;
    }
  }
  g.screen = new ScreenTarget();

  // --- Web Audio API over FFmpeg + miniaudio (libnx audout) ---
  class AudioParam {
    constructor(val, onChange) { this._v = val; this._onChange = onChange; }
    get value() { return this._v; }
    set value(v) { this._v = Number(v); this._onChange?.(); }
    setValueAtTime(v) { this.value = v; return this; }
    linearRampToValueAtTime(v) { this.value = v; return this; }
    exponentialRampToValueAtTime(v) { this.value = v; return this; }
    setTargetAtTime(v) { this.value = v; return this; }
    cancelScheduledValues() { return this; }
  }
  class AudioNode {
    constructor(ctx) { this.context = ctx; this._dests = []; }
    connect(dest) { if (dest && !this._dests.includes(dest)) this._dests.push(dest); return dest; }
    disconnect() { this._dests.length = 0; }
  }
  class GainNode extends AudioNode {
    constructor(ctx) {
      super(ctx);
      this._owners = new Set();
      this.gain = new AudioParam(1.0, () => { for (const o of this._owners) o._syncVoice(); });
    }
  }
  class StereoPannerNode extends AudioNode {
    constructor(ctx) {
      super(ctx);
      this._owners = new Set();
      this.pan = new AudioParam(0.0, () => { for (const o of this._owners) o._syncVoice(); });
    }
    setPosition(x) { this.pan.value = Math.max(-1, Math.min(1, Number(x) || 0)); }
  }
  const streamNodes = new Set();
  class AudioBufferSourceNode extends AudioNode {
    constructor(ctx) {
      super(ctx);
      this.buffer = null;
      this.loop = false;
      this.loopStart = 0;
      this.loopEnd = 0;
      this.onended = null;
      this._voiceId = 0;
      this.playbackRate = new AudioParam(1.0, () => this._syncVoice());
    }
    _computeGainPan() {
      let vol = 1.0, pan = 0.0;
      const seen = new Set();
      const walk = (node) => {
        if (!node || seen.has(node)) return;
        seen.add(node);
        if (node instanceof GainNode) { vol *= node.gain.value; node._owners.add(this); }
        if (node instanceof StereoPannerNode) { pan += node.pan.value; node._owners.add(this); }
        for (const d of (node._dests || [])) walk(d);
      };
      walk(this);
      return [Math.max(0, vol), Math.max(-1, Math.min(1, pan))];
    }
    _syncVoice() {
      if (!this._voiceId) return;
      const [vol, pan] = this._computeGainPan();
      if (g.__nxJscRuntime) g.__nx_audio_update(this._voiceId, vol, this.playbackRate.value, pan,
        !!this.loop, Number(this.loopStart) || 0, Number(this.loopEnd) || 0);
      else g.__nx_audio_update(this._voiceId, vol, this.playbackRate.value, pan);
    }
    start(when = 0, offset = 0) {
      if (!this.buffer || !this.buffer.__bufId) return;
      const [vol, pan] = this._computeGainPan();
      if (streamNodes.has(this)) throw Error('Stream already started');
      this._voiceId = g.__nx_audio_play(
        this.buffer.__bufId, vol, this.playbackRate.value, pan,
        !!this.loop, Number(this.loopStart) || 0, Number(this.loopEnd) || 0, Number(offset) || 0);
      if (this._voiceId && g.__nx_stream_playing && this.buffer.__bufId.stream) streamNodes.add(this);
    }
    stop() {
      if (this._voiceId) {
        streamNodes.delete(this);
        g.__nx_audio_stop(this._voiceId);
        this._voiceId = 0;
        this.onended?.();
      }
    }
  }
  class AudioContext {
    constructor() {
      this.state = 'running';
      this.sampleRate = 48000;
      this.destination = new AudioNode(this);
      this._t0 = g.__nx_now_ms();
    }
    get currentTime() { return (g.__nx_now_ms() - this._t0) / 1000.0; }
    resume() { this.state = 'running'; return Promise.resolve(); }
    suspend() { this.state = 'suspended'; return Promise.resolve(); }
    close() { this.state = 'closed'; return Promise.resolve(); }
    createGain() { return new GainNode(this); }
    createStereoPanner() { return new StereoPannerNode(this); }
    createPanner() { return new StereoPannerNode(this); }
    createBufferSource() { return new AudioBufferSourceNode(this); }
    decodeAudioData(arrayBuffer, onSuccess, onError) {
      const p = g.__nx_audio_decode_async(arrayBuffer).then((info) => {
        const buf = {
          __bufId: info.id,
          sampleRate: info.sampleRate,
          length: info.length,
          duration: info.length / info.sampleRate,
          numberOfChannels: 2,
          getChannelData: () => new Float32Array(0),
        };
        if (typeof onSuccess === 'function') onSuccess(buf);
        return buf;
      }, (err) => {
        if (typeof onError === 'function') onError(err);
        throw err;
      });
      return p;
    }
  }
  g.AudioContext = AudioContext;
  g.webkitAudioContext = AudioContext;

  // --- Frame tick entrypoint called from C++ Core 0 loop ---
  let prevTouchCount = 0;
  let prevTouchX0 = 0, prevTouchY0 = 0;
  g.__nx_tick = function (nowMs, btnMask, lx, ly, touchCount, tx0, ty0, tx1, ty1) {
    if (streamNodes.size) {
      for (const node of Array.from(streamNodes)) {
        if (!g.__nx_stream_playing(node._voiceId)) node.stop();
      }
    }
    // 1. Update Web Gamepad state from libnx HidNpadButton bits:
    // Switch bit layout: A=0, B=1, X=2, Y=3, LStick=4, RStick=5, L=6, R=7, ZL=8, ZR=9, Plus=10, Minus=11, Left=12, Up=13, Right=14, Down=15
    const b = btnMask >>> 0;
    const setBtn = (idx, bit) => { const on = !!(b & (1 << bit)); padButtons[idx].pressed = on; padButtons[idx].value = on ? 1 : 0; };
    setBtn(0, 1);  // B
    setBtn(1, 0);  // A
    setBtn(2, 3);  // Y
    setBtn(3, 2);  // X
    setBtn(4, 6);  // L
    setBtn(5, 7);  // R
    setBtn(6, 8);  // ZL
    setBtn(7, 9);  // ZR
    setBtn(8, 11); // MINUS
    setBtn(9, 10); // PLUS
    setBtn(10, 4); // LSTICK
    setBtn(11, 5); // RSTICK
    setBtn(12, 13);// UP
    setBtn(13, 15);// DOWN
    setBtn(14, 12);// LEFT
    setBtn(15, 14);// RIGHT
    padAxes[0] = lx;
    padAxes[1] = -ly; // Web Gamepad Y axis: down is +1, libnx stick up is +1
    primaryPad.timestamp = nowMs;

    // 2. Dispatch touch events on screen if touch state changed
    if (touchCount > 0 || prevTouchCount > 0) {
      const mkTouch = (id, x, y) => ({ identifier: id, clientX: x, clientY: y, pageX: x, pageY: y, screenX: x, screenY: y });
      const active = [];
      if (touchCount >= 1) active.push(mkTouch(0, tx0, ty0));
      if (touchCount >= 2) active.push(mkTouch(1, tx1, ty1));
      if (touchCount > prevTouchCount) {
        g.screen.dispatchEvent(Object.assign(new Event('touchstart', { bubbles: true, cancelable: true }),
          { touches: active, targetTouches: active, changedTouches: active }));
      } else if (touchCount < prevTouchCount) {
        const ended = [mkTouch(0, prevTouchX0, prevTouchY0)];
        g.screen.dispatchEvent(Object.assign(new Event('touchend', { bubbles: true, cancelable: true }),
          { touches: active, targetTouches: active, changedTouches: ended }));
      } else if (touchCount > 0 && (tx0 !== prevTouchX0 || ty0 !== prevTouchY0)) {
        g.screen.dispatchEvent(Object.assign(new Event('touchmove', { bubbles: true, cancelable: true }),
          { touches: active, targetTouches: active, changedTouches: active }));
      }
      prevTouchCount = touchCount;
      if (touchCount > 0) { prevTouchX0 = tx0; prevTouchY0 = ty0; }
    }

    // 3. Fire due timers
    for (const [id, t] of Array.from(timers.entries())) {
      if (nowMs >= t.due) {
        if (t.interval >= 0) t.due = nowMs + t.interval;
        else timers.delete(id);
        try {
          if (typeof t.fn === 'function') t.fn(...t.args);
        } catch (err) {
          g.console.error('[timer error]', err);
        }
      }
    }

    // 4. Fire queued requestAnimationFrame callbacks
    if (rafQueue.size > 0) {
      const batch = rafQueue;
      rafQueue = new Map();
      for (const cb of batch.values()) {
        try { cb(nowMs); } catch (err) { g.console.error('[rAF error]', err); }
      }
    }
  };
})(globalThis);
)JS";

}  // namespace nxrpg::jsc_mvz
