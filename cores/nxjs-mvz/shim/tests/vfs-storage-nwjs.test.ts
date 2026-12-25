import { PerformanceControllerImpl } from '../src/perf';
import { describe, expect, it, vi } from 'vitest';
import { RpgmAssetDecryptorImpl } from '../src/crypto/rpgm-decryptor';
import { DomShimControllerImpl } from '../src/dom';
import { DEFAULT_MANIFEST_PATH, MvzBootstrapImpl } from '../src/index';
import { recoverSaveSync, writeFileAtomicSync, type FsStat, type RuntimeFs } from '../src/fs-adapter';
import { isExitComboPressed, SwitchInputBridgeImpl } from '../src/input';
import { NwjsSandboxShimImpl } from '../src/nwjs';
import { IsolatedSaveStorageImpl } from '../src/storage';
import type { LaunchManifest } from '../src/types';
import { CaseInsensitiveVfsImpl } from '../src/vfs';

class MemoryRuntimeFs implements RuntimeFs {
  private files = new Map<string, Uint8Array>();
  private dirs = new Set<string>(['sdmc:/']);

  private norm(p: string): string {
    return p.replace(/\\/g, '/').replace(/\/+$/, '');
  }

  mkdirSync(path: string): number {
    const parts = this.norm(path).split('/');
    let cur = '';
    for (const part of parts) {
      cur = cur ? `${cur}/${part}` : part;
      this.dirs.add(cur);
    }
    return 0;
  }

  writeFileSync(path: string, data: ArrayBuffer | Uint8Array): void {
    const n = this.norm(path);
    const idx = n.lastIndexOf('/');
    if (idx > 0) this.mkdirSync(n.slice(0, idx));
    const bytes = data instanceof Uint8Array ? new Uint8Array(data) : new Uint8Array(data);
    this.files.set(n, bytes);
  }

  readFileSync(path: string): Uint8Array | null {
    return this.files.get(this.norm(path)) ?? null;
  }

  renameSync(fromPath: string, toPath: string): void {
    const src = this.norm(fromPath);
    const dst = this.norm(toPath);
    const data = this.files.get(src);
    if (!data) throw new Error(`ENOENT: ${src}`);
    this.files.set(dst, data);
    this.files.delete(src);
  }

  removeSync(path: string): void {
    this.files.delete(this.norm(path));
  }

  statSync(path: string): FsStat | null {
    const n = this.norm(path);
    const f = this.files.get(n);
    if (f) return { size: f.byteLength, mtime: 1000, mode: 0o100644 };
    if (this.dirs.has(n)) return { size: 0, mtime: 1000, mode: 0o040755 };
    return null;
  }

  readDirSync(path: string): string[] | null {
    const n = this.norm(path);
    if (!this.dirs.has(n)) return null;
    const prefix = `${n}/`;
    const names = new Set<string>();
    for (const k of this.files.keys()) {
      if (k.startsWith(prefix)) {
        const rest = k.slice(prefix.length);
        if (!rest.includes('/')) names.add(rest);
      }
    }
    for (const d of this.dirs) {
      if (d.startsWith(prefix)) {
        const rest = d.slice(prefix.length);
        if (rest && !rest.includes('/')) names.add(rest);
      }
    }
    return [...names];
  }
}

function makeManifest(): LaunchManifest {
  return {
    schemaVersion: 1,
    sessionId: 'test-session',
    returnTo: 'sdmc:/switch/nx.rpg/nx.rpg.nro',
    logPath: 'sdmc:/switch/nx.rpg/logs/games/mv-demo-123456.log',
    game: {
      id: 'mv-demo-123456',
      title: 'MV Demo',
      engine: 'rmmv',
      core: 'nxjs-mvz',
      gamePath: 'sdmc:/switch/nx.rpg/games/MVDemo',
      contentRoot: 'sdmc:/switch/nx.rpg/games/MVDemo/www',
      savePath: 'sdmc:/switch/nx.rpg/saves/mv-demo-123456',
      execName: 'Game',
    },
    assets: { rtpPath: '', fallbackFontPath: '' },
    runtime: {
      encoding: 'utf-8',
      rgssVersion: 0,
      cpuProfile: 'stock_1020',
      enableTouch: true,
      enableSoftwareKeyboard: true,
    },
    video: { scalingMode: 'fit', integerScale: false, vsync: true, showFps: false },
    input: { profile: 'default', swapConfirmCancel: false, exitCombo: ['L', 'R', 'PLUS'] },
    coreOptions: { mvz: { renderer: 'auto', pretendNwjs: true, maxTextureSize: 4096 } },
  };
}

describe('CaseInsensitiveVfsImpl, IsolatedSaveStorageImpl & NwjsSandboxShimImpl', () => {
  it('records map reads separately from the boot diagnostic quota', async () => {
    const mem = new MemoryRuntimeFs();
    const json = new TextEncoder().encode('{"events":[]}');
    mem.writeFileSync('sdmc:/test/data/Map001.json', json);
    mem.writeFileSync('sdmc:/test/data/Actors.json', json);
    const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), mem);
    const log = vi.fn();
    vfs.onSlowRead = log;
    await vfs.buildIndex('sdmc:/test');
    vi.stubGlobal('fetch', globalThis.fetch);
    vi.stubGlobal('XMLHttpRequest', globalThis.XMLHttpRequest);
    let clock = 0;
    const now = vi.spyOn(performance, 'now').mockImplementation(() => clock);
    try {
      vfs.installNetworkInterceptors();
      function read(path: string, callbackMs: number) {
        const xhr = new XMLHttpRequest();
        xhr.open('GET', path, false);
        xhr.onload = () => { clock += callbackMs; };
        xhr.send();
        expect(xhr.status).toBe(200);
        expect(JSON.parse(xhr.responseText)).toEqual({ events: [] });
      }
      for (let n = 0; n < 10; n++) read('data/Actors.json', 110);
      expect(log).toHaveBeenCalledTimes(10);
      read('data/Map001.json', 12);
      expect(log).toHaveBeenCalledTimes(11);
      expect(log).toHaveBeenLastCalledWith('xhr kind=map readWaitMs=0 bytes=13 prepareMs=0 handlersMs=12 decodeMs=0 nativeUtf8=false');
    } finally { now.mockRestore(); vi.unstubAllGlobals(); }
  });

  it('decodes large JSON through the native view with Unicode, BOM and fallback', async () => {
    const mem = new MemoryRuntimeFs();
    const text = JSON.stringify(['中文かな😀'.repeat(5000)]);
    const bytes = new TextEncoder().encode('x\ufeff'+text+'y').subarray(1,-1);
    mem.writeFileSync('sdmc:/test/db.json', bytes);
    const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), mem);
    await vfs.buildIndex('sdmc:/test');
    const native = vi.fn((view: Uint8Array) => new TextDecoder().decode(view));
    vi.stubGlobal('Switch',{nxrpgUtf8:native});
    vi.stubGlobal('fetch', globalThis.fetch); vi.stubGlobal('XMLHttpRequest', globalThis.XMLHttpRequest);
    try {
      vfs.installNetworkInterceptors();
      for (const type of ['json','text','arraybuffer'] as const) {
        const xhr = new XMLHttpRequest(); xhr.open('GET','db.json',false); xhr.responseType=type; xhr.send();
        if (type === 'json') { expect(xhr.response).toEqual(JSON.parse(text)); native.mockImplementationOnce(()=>{throw Error();}); }
        else if (type === 'text') expect(xhr.responseText).toBe(text);
        else expect(new Uint8Array(xhr.response)).toEqual(bytes);
      }
      expect(native).toHaveBeenCalledTimes(2);
    } finally { vi.unstubAllGlobals(); }
  });

  it('overlaps a large database with startup, reuses it once and retries short reads', async () => {
    const mem = new MemoryRuntimeFs(), path = 'sdmc:/test/data/CommonEvents.json';
    const bytes = new Uint8Array(2 * 1048576); bytes[0] = 91;
    mem.writeFileSync(path, bytes);
    const readFile = vi.fn(async () => bytes);
    Object.assign(mem, { readFile });
    const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), mem);
    const log = vi.fn(); vfs.onSlowRead = log;
    await vfs.buildIndex('sdmc:/test');
    vfs.prefetchDatabase(); vfs.prefetchDatabase();
    expect(readFile).toHaveBeenCalledOnce();
    expect((await vfs.readAssetAsync('data/commonevents.json'))?.bytes[0]).toBe(91);
    expect(readFile).toHaveBeenCalledOnce();
    expect(log).toHaveBeenCalledWith(expect.stringContaining('database reused=true'));
    readFile.mockResolvedValueOnce(new Uint8Array([0]));
    vfs.prefetchDatabase();
    expect((await vfs.readAssetAsync('data/CommonEvents.json'))?.bytes[0]).toBe(91);
    expect(readFile).toHaveBeenCalledTimes(3);
    vfs.prefetchPaused = true; vfs.prefetchDatabase(); expect(readFile).toHaveBeenCalledTimes(3);
  });

  it('warms only a definite next picture, shares one read and expires unused bytes', async () => {
    vi.useFakeTimers();
    const mem = new MemoryRuntimeFs();
    const readFile = vi.fn(async (path: string) => mem.readFileSync(path));
    Object.assign(mem, { readFile });
    mem.writeFileSync('sdmc:/test/img/pictures/肖像.png', new Uint8Array([42]));
    const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), mem);
    await vfs.buildIndex('sdmc:/test');
    class Interpreter {
      _waitMode = 'message'; _index = 0;
      _list = [{ code: 102, parameters: [] }, { code: 231, parameters: [1, '肖像'] }];
      command101() { return false; }
    }
    try {
      new PerformanceControllerImpl().observePictures({ Game_Interpreter: Interpreter }, vfs);
      const event = new Interpreter();
      expect(event.command101()).toBe(false);
      expect(readFile).not.toHaveBeenCalled();
      event._index = 1;
      event.command101(); event.command101();
      expect(readFile).toHaveBeenCalledTimes(1);
      expect((await vfs.readAssetAsync('img/pictures/肖像.png'))?.bytes[0]).toBe(42);
      expect(vfs.prefetchHits).toBe(1);
      event.command101();
      await vi.advanceTimersByTimeAsync(5100);
      await vfs.readAssetAsync('img/pictures/肖像.png');
      expect(readFile).toHaveBeenCalledTimes(3);
      vfs.prefetchPaused = true;
      event.command101();
      expect(readFile).toHaveBeenCalledTimes(3);
    } finally { vi.useRealTimers(); }
  });

  it('trims idle textures immediately on a large native spike and pauses speculative reads', () => {
    vi.useFakeTimers();
    const perf = new PerformanceControllerImpl();
    const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), new MemoryRuntimeFs());
    perf.observePictures({}, vfs);
    let used = 1083;
    const gc = { maxIdle: 3600, run: vi.fn(() => expect(gc.maxIdle).toBe(300)) };
    vi.stubGlobal('Switch', { memoryUsage: () => ({ nativeHeapTotal: 3110 * 1048576, nativeHeapUsed: used * 1048576 }) });
    vi.stubGlobal('Graphics', { _app: { renderer: { textureGC: gc } } });
    try {
      perf.installMemoryPressureGuard(4096);
      vi.advanceTimersByTime(5000);
      used = 2031;
      vi.advanceTimersByTime(5000);
      expect(vfs.prefetchPaused).toBe(true);
      expect(gc.maxIdle).toBe(3600);
      used = 1085;
      vi.advanceTimersByTime(5000);
      expect(vfs.prefetchPaused).toBe(false);
      used = 2031;
      vi.advanceTimersByTime(5000);
      expect(gc.run).toHaveBeenCalledOnce();
    } finally { perf.restoreStockClocks(); vi.unstubAllGlobals(); vi.useRealTimers(); }
  });

  it('keeps parallel boot reads ordered even after cancellation and failure', async () => {
    class Boot {}
    const mem = new MemoryRuntimeFs();
    const pending: Array<{ resolve: (data: Uint8Array) => void; reject: (err: Error) => void }> = [];
    Object.assign(mem, { readFile: () => new Promise<Uint8Array>((resolve, reject) => pending.push({ resolve, reject })) });
    mem.writeFileSync('sdmc:/test/db', new Uint8Array([1]));
    const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), mem);
    await vfs.buildIndex('sdmc:/test');
    vi.stubGlobal('Scene_Boot', Boot);
    vi.stubGlobal('SceneManager', { _scene: new Boot() });
    vi.stubGlobal('fetch', globalThis.fetch);
    vi.stubGlobal('XMLHttpRequest', globalThis.XMLHttpRequest);
    try {
      vfs.installNetworkInterceptors();
      const seen: string[] = [];
      const send = (id: string) => {
        const x = new XMLHttpRequest(); x.open('GET', 'db');
        x.onload = () => seen.push(id); x.onerror = () => seen.push('error'); x.send(); return x;
      };
      send('a'); send('b'); const c = send('c'); send('d');
      expect(pending.length).toBe(2);
      pending[1].resolve(new Uint8Array([2]));
      await vi.waitFor(() => expect(pending.length).toBe(3));
      expect(seen).toEqual([]);
      c.abort(); pending[2].resolve(new Uint8Array([3]));
      await vi.waitFor(() => expect(pending.length).toBe(4));
      pending[3].resolve(new Uint8Array([4])); pending[0].reject(new Error('SD'));
      await vi.waitFor(() => expect(seen).toEqual(['error', 'b', 'd']));
    } finally { vi.unstubAllGlobals(); }
  });

  it('queues SD reads in pairs, cancels stale requests and preserves sync XHR', async () => {
    const mem = new MemoryRuntimeFs();
    const pending: Array<(b: Uint8Array) => void> = [];
    const readFile = vi.fn(() => new Promise<Uint8Array>(done => pending.push(done)));
    Object.assign(mem, { readFile });
    mem.writeFileSync('sdmc:/test/地図.json', new Uint8Array([65]));
    const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), mem);
    await vfs.buildIndex('sdmc:/test');
    const g = globalThis as any;
    const save = [g.fetch, g.XMLHttpRequest];
    try {
      vfs.installNetworkInterceptors();
      const request = (async: boolean) => {
        const x = new XMLHttpRequest(); x.open('GET', '地図.json', async); x.send(); return x;
      };
      const a = request(true), b = request(true), stale = request(true), c = request(true);
      stale.abort();
      expect(readFile).toHaveBeenCalledTimes(2);
      expect(request(false).responseText).toBe('A');
      a.open('GET', '地図.json', false); a.send();
      pending[0](new Uint8Array([66])); pending[1](new Uint8Array([67]));
      await vi.waitFor(() => expect(pending.length).toBe(3));
      pending[2](new Uint8Array([68]));
      await vi.waitFor(() => expect(c.responseText).toBe('D'));
      expect([a.responseText, b.responseText, stale.status]).toEqual(['A', 'C', 0]);
      readFile.mockRejectedValueOnce(new Error('SD'));
      const failed = request(true);
      await vi.waitFor(() => expect(failed.readyState).toBe(4));
      expect(failed.status).toBe(0);
    } finally { [g.fetch, g.XMLHttpRequest] = save; }
  });

  it('lets startup recorder probes fall back without capture and preserves native recorders', () => {
    const dom = new DomShimControllerImpl(new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), new MemoryRuntimeFs()));
    vi.stubGlobal('MediaRecorder', undefined);
    try {
      dom.install(makeManifest());
      expect(MediaRecorder.isTypeSupported('video/webm')).toBe(false);
      expect(['video/mp4', 'video/webm', ''].filter(MediaRecorder.isTypeSupported)).toEqual([]);
      expect(() => new MediaRecorder({} as MediaStream)).toThrow(/unavailable/);
      const native = class { static isTypeSupported() { return true; } };
      vi.stubGlobal('MediaRecorder', native);
      dom.install(makeManifest());
      expect(MediaRecorder).toBe(native);
    } finally { vi.unstubAllGlobals(); }
  });

  it('prioritizes boot images behind active reads without dropping queued files', async () => {
    const mem = new MemoryRuntimeFs(), paths = ['a.png', 'b.png', 'c.png', 'img/system/Window.png'];
    for (const p of paths) mem.writeFileSync('sdmc:/test/' + p, new Uint8Array([1]));
    const reads: string[] = [], release: Array<() => void> = [];
    Object.assign(mem, { readFile: (p: string) => new Promise(resolve => {
      reads.push(p); release.push(() => resolve(new Uint8Array([1])));
    }) });
    const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), mem);
    await vfs.buildIndex('sdmc:/test');
    const all = paths.map(p => vfs.readAssetAsync(p));
    expect(reads.length).toBe(2);
    release[0](); await all[0]; expect(reads[2]).toContain('Window.png');
    release[1](); await all[1]; expect(reads[3]).toContain('c.png');
    release[2](); release[3](); expect((await Promise.all(all)).every(Boolean)).toBe(true);
  });

  it('lets MV paint its loading screen before decode, after decode and across src changes', async () => {
    const mem = new MemoryRuntimeFs();
    const url = 'img/system/Loading.png';
    mem.writeFileSync('sdmc:/test/' + url, new Uint8Array([1]));
    Object.assign(mem, { freshReadBuffers: true, readFile: async () => new ArrayBuffer(1) });
    const native = { width: 400, height: 100 };
    let finish!: (img: typeof native) => void;
    const pending = new Promise<typeof native>(resolve => { finish = resolve; });
    vi.stubGlobal('Image', class { static nxrpgDecode = () => pending; });
    const draw = vi.fn((src: unknown) => { if (src !== native) throw new Error('Image or Canvas expected'); });
    vi.stubGlobal('OffscreenCanvas', class { getContext() { return { drawImage: draw }; } });
    try {
      const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), mem);
      await vfs.buildIndex('sdmc:/test');
      const log = vi.fn();
      new DomShimControllerImpl(vfs, undefined, log).install(makeManifest());
      const ctx = document.createElement('canvas').getContext('2d')!;
      const img = new Image();
      img.src = url;
      const paint = (count: number) => {
        if (count >= 20) ctx.drawImage(img, (816 - img.width) / 2, (624 - img.height) / 2);
      };
      paint(19); paint(20); paint(21);
      expect(draw).not.toHaveBeenCalled();
      expect(log).toHaveBeenCalledWith('[INFO] loading image draw deferred');
      finish(native);
      await vi.waitFor(() => expect(img.complete).toBe(true));
      paint(22);
      expect(draw).toHaveBeenCalledWith(native, 208, 262);
      ctx.drawImage(img, 1, 2, 3, 4);
      expect(draw).toHaveBeenLastCalledWith(native, 1, 2, 3, 4);
      ctx.drawImage(img, 1, 2, 3, 4, 5, 6, 7, 8);
      expect(draw).toHaveBeenLastCalledWith(native, 1, 2, 3, 4, 5, 6, 7, 8);
      img.src = '';
      paint(23);
      img.onerror = vi.fn();
      img.src = 'missing.png';
      await vi.waitFor(() => expect(img.onerror).toHaveBeenCalledOnce());
      paint(24);
      expect(draw).toHaveBeenCalledTimes(3);
      expect(() => ctx.drawImage({} as HTMLImageElement, 0, 0)).toThrow('Image or Canvas expected');
    } finally { vi.unstubAllGlobals(); }
  });

  it('transfers exclusive image reads once and releases failed jobs for retry', async () => {
    const mem = new MemoryRuntimeFs();
    const readFile = vi.fn(async () => new Uint8Array([1, 2, 3]).buffer);
    Object.assign(mem, { readFile, freshReadBuffers: true });
    mem.writeFileSync('sdmc:/test/pic.png', new Uint8Array([1]));
    const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), mem);
    await vfs.buildIndex('sdmc:/test');
    const decode = vi.fn(async (bytes: ArrayBuffer) => {
      const input = structuredClone(bytes, { transfer: [bytes] });
      return { width: input.byteLength, height: 2 };
    }).mockRejectedValueOnce(new Error('decode'));
    vi.stubGlobal('Image', class { static nxrpgDecode = decode; });
    const blob = vi.spyOn(URL, 'createObjectURL');
    try {
      new DomShimControllerImpl(vfs).install(makeManifest());
      const a = new Image(), b = new Image();
      a.onerror = vi.fn(); a.src = 'pic.png';
      await vi.waitFor(() => expect(a.onerror).toHaveBeenCalledOnce());
      a.src = b.src = 'pic.png';
      await vi.waitFor(() => expect(a.complete && b.complete).toBe(true));
      expect([a.width, b.width, vfs.directImages, vfs.directImageBytes]).toEqual([3, 3, 1, 3]);
      expect(readFile).toHaveBeenCalledTimes(2);
      expect(blob).not.toHaveBeenCalled();
    } finally { blob.mockRestore(); vi.unstubAllGlobals(); }
  });

  it('keeps all colliding font spellings and resets the compact index on rebuild', async () => {
    const mem = new MemoryRuntimeFs();
    const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), mem);
    const paths = ['FONT.ttf', 'Font.ttf', 'font.ttf'].map(n => `sdmc:/test/fonts/${n}`);
    for (const path of paths) mem.writeFileSync(path, new Uint8Array([1]));
    await vfs.buildIndex('sdmc:/test');
    expect(vfs.fontPaths()).toEqual(paths);
    expect(vfs.size()).toBe(3);
    expect(vfs.resolveAssetPath('fonts/fONT.ttf')).toBeNull();
    await vfs.buildIndex('sdmc:/other');
    expect(vfs.size()).toBe(0);
    expect(vfs.fontPaths()).toEqual([]);
  });

  it('decodes concurrent local images once and forgets them after completion', async () => {
    const mem = new MemoryRuntimeFs();
    const readFile = vi.fn(async () => new Uint8Array([1]));
    Object.assign(mem, { readFile });
    mem.writeFileSync('sdmc:/test/pic.png', new Uint8Array([1]));
    const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), mem);
    await vfs.buildIndex('sdmc:/test');
    const images: any[] = [];
    vi.stubGlobal('Image', class { width = 9; height = 4; constructor() { images.push(this); } });
    const revoke = vi.spyOn(URL, 'revokeObjectURL');
    try {
      const dom = new DomShimControllerImpl(vfs);
      dom.install(makeManifest());
      const a = new Image(), b = new Image(), c = new Image();
      a.src = b.src = c.src = 'pic.png';
      a.src = '';
      await vi.waitFor(() => expect(images.length).toBe(1));
      images[0].onload();
      await vi.waitFor(() => expect(b.complete && c.complete).toBe(true));
      expect(a.width).toBe(0);
      expect(b.width).toBe(9);
      expect(readFile).toHaveBeenCalledTimes(1);
      b.src = 'pic.png';
      await vi.waitFor(() => expect(images.length).toBe(2));
      images[1].onerror(new Error('failed'));
      expect(revoke).toHaveBeenCalledTimes(2);
    } finally { revoke.mockRestore(); vi.unstubAllGlobals(); }
  });

  it.each(['rmmv', 'rmmz'] as const)('handles plugin DOM lifecycle, media and XHR for %s', async engine => {
    const manifest = makeManifest();
    manifest.game.engine = engine;
    const fs = new MemoryRuntimeFs();
    fs.writeFileSync(`${manifest.game.contentRoot}/movies/动画.webm`, new Uint8Array([1, 2]));
    const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), fs);
    await vfs.buildIndex(manifest.game.contentRoot);
    const render = vi.fn(), drawImage = vi.fn(), destroy = vi.fn();
    const renderer = { render };
    class Media extends EventTarget {
      src = ''; paused = true; readyState = 3; videoWidth = 320; videoHeight = 240;
      async play() { this.paused = false; }
      pause() { this.paused = true; }
    }
    const media = new Media();
    vi.stubGlobal('Video', class { constructor() { return media; } });
    vi.stubGlobal('Audio', Media);
    vi.stubGlobal('Graphics', { width: 800, height: 600, _renderer: renderer });
    vi.stubGlobal('OffscreenCanvas', class { getContext() { return { drawImage }; } });
    vi.stubGlobal('PIXI', { Sprite: class {
      texture = { baseTexture: { update: vi.fn() } }; destroy = destroy;
    }, Texture: { from: vi.fn() } });
    vi.stubGlobal('fetch', globalThis.fetch);
    vi.stubGlobal('XMLHttpRequest', globalThis.XMLHttpRequest);
    try {
      vfs.installNetworkInterceptors();
      new DomShimControllerImpl(vfs).install(manifest);
      const parent = document.createElement('div'), child = document.createElement('div');
      const fragment = document.createDocumentFragment();
      fragment.appendChild(child);
      document.body.appendChild(parent);
      parent.appendChild(fragment);
      expect(fragment.hasChildNodes()).toBe(false);
      expect(document.contains(child)).toBe(true);
      child.classList.add('menu', 'hud');
      expect(document.getElementsByClassName('menu hud')[0]).toBe(child);
      child.removeAttribute('class');
      expect(child.hasAttribute('class')).toBe(false);
      const changed = vi.fn();
      document.addEventListener('fullscreenchange', changed, { once: true });
      await child.requestFullscreen();
      expect(document.fullscreenElement).toBe(child);
      await document.exitFullscreen();
      expect(changed).toHaveBeenCalledTimes(1);
      child.remove();
      expect(parent.contains(child)).toBe(false);
      const movie = document.createElement('video');
      movie.id = 'GameVideo';
      // Graphics._onTouchEnd also runs on the first controller keydown.
      await expect(movie.play()).resolves.toBeUndefined();
      expect(movie.paused).toBe(true);
      expect(renderer.render).toBe(render);
      movie.src = 'Movies/missing.webm';
      await expect(movie.play()).rejects.toThrow('Media source unavailable');
      movie.src = 'Movies/动画.webm';
      movie.onloadeddata = vi.fn();
      movie.load();
      expect(media.src).toContain('movies/%E5%8A%A8%E7%94%BB.webm');
      media.dispatchEvent(new Event('canplay'));
      media.dispatchEvent(new Event('canplaythrough'));
      expect(movie.onloadeddata).toHaveBeenCalledTimes(1);
      await movie.play();
      renderer.render('scene');
      expect(drawImage).toHaveBeenCalledWith(media, 0, 0, 800, 600);
      media.dispatchEvent(new Event('ended'));
      expect(renderer.render).toBe(render);
      expect(destroy).toHaveBeenCalledOnce();
      const audio = document.createElement('audio');
      audio.src = 'blob:fixture';
      await audio.play();
      expect(audio.paused).toBe(false);
      audio.pause();
      expect(audio.paused).toBe(true);
      const xhr = new XMLHttpRequest(), states: number[] = [];
      xhr.onreadystatechange = () => states.push(xhr.readyState);
      xhr.open('GET', 'movies/动画.webm');
      const loaded = new Promise<void>((resolve, reject) => { xhr.onload = () => resolve(); xhr.onerror = reject; });
      xhr.send();
      await loaded;
      expect(states).toEqual([1, 2, 3, 4]);
      expect(xhr.getResponseHeader('Content-Length')).toBe('2');
      xhr.open('GET', 'other');
      expect(xhr.getAllResponseHeaders()).toBe('');
    } finally { vi.unstubAllGlobals(); }
  });

  it('uses the same save permissions for Node callbacks and promises', async () => {
    const shim = new NwjsSandboxShimImpl(new MemoryRuntimeFs());
    const g = globalThis as any;
    for (const key of ['nw', 'process', 'require']) vi.stubGlobal(key, g[key]);
    try {
      shim.install(makeManifest());
      const fs = g.require('node:fs'), promises = g.require('fs/promises');
      await promises.writeFile('save/测试.rmmzsave', 'data');
      const result = await new Promise((resolve, reject) => fs.readFile('save/测试.rmmzsave', 'utf8',
        (err: unknown, text: string) => err ? reject(err) : resolve(text)));
      expect(result).toBe('data');
      await promises.appendFile('save/测试.rmmzsave', '🌙');
      expect(fs.readFileSync('save/测试.rmmzsave', 'utf8')).toBe('data🌙');
      await expect(promises.appendFile('data/System.json', 'x')).rejects.toThrow(/EROFS/);
      const fired = vi.fn();
      g.process.once('test', fired);
      g.process.emit('test', 42);
      g.process.emit('test', 43);
      expect(fired).toHaveBeenCalledTimes(1);
      expect(fired).toHaveBeenCalledWith(42);
      await expect(promises.writeFile('data/System.json', 'x')).rejects.toThrow(/EROFS/);
      const exit = shim.onQuit = vi.fn();
      g.nw.Window.get().close();
      expect(exit).toHaveBeenCalledOnce();
      g.nw.Clipboard.get().set('中文');
      expect(g.nw.Clipboard.get().get()).toBe('中文');
    } finally { vi.unstubAllGlobals(); }
  });

  it('clears session-only storage on relaunch without changing persistent values', async () => {
    const storage = new IsolatedSaveStorageImpl(new MemoryRuntimeFs());
    await storage.install(makeManifest());
    sessionStorage.setItem('key', 'session');
    localStorage.setItem('key', 'persistent');
    expect(sessionStorage.getItem('key')).toBe('session');
    await storage.install(makeManifest());
    expect(sessionStorage.length).toBe(0);
    expect(localStorage.getItem('key')).toBe('persistent');
  });

  it('exports save thumbnails from the same 2D surface and propagates encoding errors', async () => {
    const encode = vi.fn((...args: any[]) => `data:${args[0]};base64,AA==`);
    const blob = new Blob(['pixel']);
    const convert = vi.fn(async () => blob);
    vi.stubGlobal('OffscreenCanvas', class { toDataURL = encode; convertToBlob = convert; getContext() { return {}; } });
    try {
      new DomShimControllerImpl(new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), new MemoryRuntimeFs())).install(makeManifest());
      const canvas = document.createElement('canvas');
      canvas.getContext('2d');
      canvas.width = 441.6;
      expect(canvas.width).toBe(441);
      await expect(new Promise(resolve => canvas.toBlob(resolve, 'image/jpeg', 0.8))).resolves.toBe(blob);
      expect(convert).toHaveBeenCalledWith({ type: 'image/jpeg', quality: 0.8 });
      expect(canvas.toDataURL()).toBe('data:image/png;base64,AA==');
      expect(canvas.toDataURL('IMAGE/JPEG', 0.7)).toBe('data:image/jpeg;base64,AA==');
      expect(encode).toHaveBeenLastCalledWith('image/jpeg', 0.7);
      encode.mockImplementationOnce(() => { throw new Error('encode'); });
      expect(() => canvas.toDataURL()).toThrow('encode');
      canvas.width = 0;
      expect(canvas.toDataURL()).toBe('data:,');
      expect(encode).toHaveBeenCalledTimes(3);
    } finally { vi.unstubAllGlobals(); }
  });

  it('keeps dialogue timing separate from a longer non-dialogue frame', () => {
    vi.useFakeTimers();
    const perf = new PerformanceControllerImpl(), log = vi.fn();
    class Message { _textState = {}; update() { return 7; } }
    const message = new Message();
    const manager = { updateScene() { return message.update(); } };
    try {
      vi.stubGlobal('Switch', { memoryUsage: () => ({}) });
      perf.observeScene(manager, { Window_Message: Message });
      perf.installMemoryPressureGuard(4096, log);
      perf.recordFrame(0);
      expect(manager.updateScene()).toBe(7);
      manager.updateScene();
      perf.recordFrame(90);
      perf.recordFrame(290);
      vi.advanceTimersByTime(5000);
      expect(log.mock.calls[0][0]).toMatch(/worstMs=200 .*dialogueMs=90 dialogue\[.*ticks=2 .*active=1/);
    } finally { perf.restoreStockClocks(); vi.useRealTimers(); }
  });

  it('reuses stock MV widths by font, invalidates on face changes and leaves plugins alone', () => {
    const measureText = vi.fn(() => ({ width: 19 }));
    class Bitmap {
      font = '16px Test';
      _makeFontNameText() { return this.font; }
      _context = { font: '', save() {}, restore() {}, measureText };
      measureTextWidth(_text: string) { return 0; }
    }
    Bitmap.prototype.measureTextWidth = Function(`return function(text) {
      var context = this._context; context.save(); context.font = this._makeFontNameText();
      var width = context.measureText(text).width; context.restore(); return width;
    }`)();
    const perf = new PerformanceControllerImpl();
    perf.observeScene({}, { Bitmap });
    const b = new Bitmap();
    expect(b.measureTextWidth('字')).toBe(19);
    expect(b.measureTextWidth('字')).toBe(19);
    expect(measureText).toHaveBeenCalledOnce();
    b.font = '24px Test'; b.measureTextWidth('字');
    perf.invalidateWidths(); b.measureTextWidth('字');
    expect(measureText).toHaveBeenCalledTimes(3);
    class Custom { calls = 0; measureTextWidth() { return ++this.calls; } }
    perf.observeScene({}, { Bitmap: Custom });
    const custom = new Custom();
    expect([custom.measureTextWidth(), custom.measureTextWidth()]).toEqual([1, 2]);
  });

  it('observes scene timing without changing plugin arguments, return values or errors', () => {
    const manager = { x: 3, updateScene(n: number) { return this.x + n; }, changeScene() { throw new Error('stop'); } };
    const perf = new PerformanceControllerImpl();
    perf.observeScene(manager);
    expect(manager.updateScene(4)).toBe(7);
    expect(() => manager.changeScene()).toThrow('stop');
  });

  it('releases only shim-owned URLs on image success, failure, reuse and reset', async () => {
    const mem = new MemoryRuntimeFs();
    mem.writeFileSync('sdmc:/test/image.png', new Uint8Array([1]));
    const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), mem);
    await vfs.buildIndex('sdmc:/test');
    const images: any[] = [];
    vi.stubGlobal('Image', class {
      width = 4; height = 2;
      constructor() { images.push(this); }
    });
    const release = vi.spyOn(URL, 'revokeObjectURL');
    try {
      new DomShimControllerImpl(vfs).install(makeManifest());
      const image = new Image();
      const loaded = vi.fn();
      image.onload = loaded;
      image.src = 'image.png';
      const stale = images[0].onload;
      image.src = 'image.png';
      stale();
      expect(loaded).not.toHaveBeenCalled();
      images[1].onload();
      expect(loaded).toHaveBeenCalledTimes(1);
      expect(image.width).toBe(4);
      image.src = 'image.png';
      images[2].onerror(new Error('decode'));
      image.src = 'image.png';
      image.src = '';
      expect((image as any).nativeImg).toBeNull();
      image.src = 'blob:caller';
      images[4].onload();
      expect(release.mock.calls.map(c => c[0])).toEqual(images.slice(0, 4).map(i => i.src));
    } finally { release.mockRestore(); vi.unstubAllGlobals(); }
  });

  it('hands off fresh reads but keeps shared and offset XHR buffers isolated', async () => {
    const mem = new MemoryRuntimeFs();
    mem.writeFileSync('sdmc:/test/b.bin', new Uint8Array([0]));
    const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), mem);
    await vfs.buildIndex('sdmc:/test');
    const g = globalThis as any;
    const save = [g.fetch, g.XMLHttpRequest];
    try {
      vfs.installNetworkInterceptors();
      const read = () => {
        const xhr = new XMLHttpRequest();
        xhr.open('GET', 'b.bin', false);
        xhr.responseType = 'arraybuffer'; xhr.send(); return xhr.response;
      };
      const bytes = new Uint8Array([1, 2, 3]);
      (mem as RuntimeFs).readFileSync = () => bytes.buffer;
      expect(read()).not.toBe(bytes.buffer);
      Object.assign(mem, { freshReadBuffers: true });
      expect(read()).toBe(bytes.buffer);
      mem.readFileSync = () => bytes.subarray(1);
      const view = new Uint8Array(read());
      expect([...view]).toEqual([2, 3]);
      view[0] = 42;
      expect(bytes[1]).toBe(2);
    } finally { [g.fetch, g.XMLHttpRequest] = save; }
  });

  it('samples frame gaps, trims only idle GPU textures under sustained pressure, and restores settings', () => {
    vi.useFakeTimers();
    const perf = new PerformanceControllerImpl();
    const log = vi.fn(), clearTextureCache = vi.fn();
    const gc = { maxIdle: 3600, run: vi.fn(() => { expect(gc.maxIdle).toBe(60); }) };
    vi.stubGlobal('Switch', { memoryUsage: () => ({ nativeHeapUsed: 91, nativeHeapTotal: 100 }) });
    vi.stubGlobal('Graphics', { _renderer: { textureGC: gc } });
    vi.stubGlobal('PIXI', { utils: { clearTextureCache } });
    try {
      perf.installMemoryPressureGuard(4096, log);
      perf.recordFrame(0);
      perf.recordFrame(16);
      perf.recordUpload(12, true);
      perf.recordFrame(49);
      perf.recordFrame(5060);
      vi.advanceTimersByTime(5000);
      expect(log.mock.calls[0][0]).toContain('frames=2 over25ms=1 worstMs=33');
      expect(log.mock.calls[0][0]).toContain('avgMs=24.50 uploads=1 direct=1 uploadMs=12 slowWithUpload8ms=1 worstFrameUploadMs=12');
      expect(gc.run).toHaveBeenCalledOnce();
      vi.advanceTimersByTime(25000);
      expect(gc.run).toHaveBeenCalledTimes(1);
      expect(gc.maxIdle).toBe(3600);
      expect(clearTextureCache).not.toHaveBeenCalled();
      perf.restoreStockClocks();
      vi.advanceTimersByTime(60000);
      expect(gc.run).toHaveBeenCalledTimes(1);
    } finally { perf.restoreStockClocks(); vi.useRealTimers(); vi.unstubAllGlobals(); }
  });

  it.each(['rmmv', 'rmmz'] as const)('uploads fresh canvas pixels without staging or dropping GL overloads for %s', engine => {
    const g = globalThis as any;
    const gl = { texImage2D: vi.fn(), texSubImage2D: vi.fn() };
    const original = gl.texImage2D, sub = gl.texSubImage2D;
    const data = new Uint8ClampedArray(12).subarray(4, 12);
    const read = vi.fn(() => ({ data }));
    vi.stubGlobal('screen', { getContext: () => gl });
    vi.stubGlobal('OffscreenCanvas', class { getContext() { return { getImageData: read }; } });
    try {
      const dom = new DomShimControllerImpl(new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), new MemoryRuntimeFs()));
      const manifest = makeManifest();
      manifest.game.engine = engine;
      dom.install(manifest);
      g.document.createElement('canvas').getContext('webgl');
      const source = g.document.createElement('canvas');
      source.width = 2; source.height = 1;
      gl.texImage2D(3553, 0, 6408, 6408, 5121, source);
      expect(read).toHaveBeenCalledWith(0, 0, 2, 1);
      expect(original.mock.calls[0].slice(0, 8)).toEqual([3553, 0, 6408, 2, 1, 0, 6408, 5121]);
      expect(original.mock.calls[0][8].byteOffset).toBe(4);
      data[0] = 77;
      gl.texSubImage2D(3553, 0, 3, 4, 6408, 5121, source);
      expect(sub.mock.calls[0][8][0]).toBe(77);
      expect(sub.mock.calls[0].slice(0, 8)).toEqual([3553, 0, 3, 4, 2, 1, 6408, 5121]);
      const raw = new Uint8Array(20);
      gl.texImage2D(3553, 0, 6408, 2, 1, 0, 6408, 5121, raw, 4);
      expect(original.mock.calls[1].slice(8)).toEqual([raw, 4]);
      expect(read).toHaveBeenCalledTimes(2);
    } finally { vi.unstubAllGlobals(); }
  });

  it('submits every mutable raster and falls back on resize or partial writes', () => {
    const g = globalThis as any;
    const read = vi.fn(() => ({ data: new Uint8ClampedArray(8) }));
    const raw = vi.fn(), update = vi.fn();
    const fast = vi.fn().mockReturnValueOnce(3).mockReturnValueOnce(3);
    const gl = { texImage2D: raw, texSubImage2D: update, nxrpgUploadImage: fast };
    vi.stubGlobal('screen', { getContext: () => gl });
    vi.stubGlobal('OffscreenCanvas', class { getContext() { return { getImageData: read }; } });
    try {
      const dom = new DomShimControllerImpl(new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), new MemoryRuntimeFs()));
      dom.install(makeManifest());
      g.document.createElement('canvas').getContext('webgl');
      const c = g.document.createElement('canvas'); c.width = 2; c.height = 1;
      gl.texImage2D(3553, 0, 6408, 6408, 5121, c);
      gl.texSubImage2D(3553, 0, 0, 0, 6408, 5121, c);
      expect(read).not.toHaveBeenCalled();
      c.width = 2;
      gl.texImage2D(3553, 0, 6408, 6408, 5121, c);
      gl.texSubImage2D(3553, 0, 1, 0, 6408, 5121, c);
      expect(read).toHaveBeenCalledTimes(2);
      expect(fast).toHaveBeenCalledTimes(3);
      expect(raw).toHaveBeenCalledOnce(); expect(update).toHaveBeenCalledOnce();
    } finally { vi.unstubAllGlobals(); }
  });

  it('uses static image uploads only for exact Pixi layouts and counts skips separately', () => {
    const g = globalThis as any;
    const fallback = vi.fn(), partial = vi.fn();
    const fast = vi.fn().mockReturnValueOnce(1).mockReturnValueOnce(2);
    const gl = { texImage2D: fallback, texSubImage2D: partial, nxrpgUploadImage: fast };
    vi.stubGlobal('screen', { getContext: () => gl });
    try {
      const dom = new DomShimControllerImpl(new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), new MemoryRuntimeFs()));
      const report = vi.fn();
      dom.onUpload = report;
      dom.install(makeManifest());
      g.document.createElement('canvas').getContext('webgl');
      const source = Object.assign(new g.Image(), { complete: true, nativeImg: {}, naturalWidth: 3, naturalHeight: 4 });
      gl.texImage2D(3553, 0, 6408, 6408, 5121, source);
      gl.texSubImage2D(3553, 0, 0, 0, 6408, 5121, source);
      expect(report.mock.calls.map(c => c.slice(1))).toEqual([[true, 1, 48], [true, 2, 48]]);
      gl.texSubImage2D(3553, 0, 1, 0, 6408, 5121, source);
      gl.texImage2D(3553, 1, 6408, 6408, 5121, source);
      gl.texImage2D(3553, 0, 6408, 6408, 5121, source);
      expect(fast).toHaveBeenCalledTimes(3);
      expect(fallback).toHaveBeenCalledTimes(2);
      expect(partial).toHaveBeenCalledOnce();
    } finally { vi.unstubAllGlobals(); }
  });

  it('indexes picture subtrees once on demand and drops cached names on rebuild', async () => {
    const mem = new MemoryRuntimeFs(), root = 'sdmc:/test';
    const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), mem);
    for (const name of ['img/pictures/Title.png','img/pictures/22/a.rpgmvp','img/pictures/23/子/花.png','fonts/Test.ttf'])
      mem.writeFileSync(`${root}/${name}`, new Uint8Array([1]));
    const read = vi.spyOn(mem, 'readDirSync');
    await vfs.buildIndex(root, undefined, true);
    expect(vfs.pendingDirectories).toBe(2);
    expect(vfs.size()).toBe(2);
    expect(vfs.fontPaths()).toEqual([root+'/fonts/Test.ttf']);
    expect(vfs.resolveAssetPath('IMG/Pictures/22/A.png')).toBe(root+'/img/pictures/22/a.rpgmvp');
    expect(vfs.resolveAssetPath('img/pictures/22/a.rpgmvp')).toBeTruthy();
    expect(read.mock.calls.filter(([path]) => path.endsWith('/22'))).toHaveLength(1);
    expect(vfs.resolveAssetPath('img/pictures/23/子/花.png')).toBeTruthy();
    expect(vfs.lazyScans).toBe(2);
    mem.removeSync(root+'/img/pictures/22/a.rpgmvp');
    await vfs.buildIndex(root, undefined, true);
    expect(vfs.resolveAssetPath('img/pictures/22/a.png')).toBeNull();
  });

  it('keeps exact Unicode asset spellings and uses only unambiguous NFC aliases', async () => {
    const mem = new MemoryRuntimeFs();
    const root = 'sdmc:/games/冒険 한글🌙';
    const file = 'img/Café 𠮷.png';
    mem.writeFileSync(`${root}/${file}`, new Uint8Array([1]));
    const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), mem);
    await vfs.buildIndex(root);
    expect(vfs.resolveAssetPath('https://example.invalid/' + encodeURI(file.normalize('NFD')))).toBe(`${root}/${file}`);
    mem.writeFileSync(`${root}/${file.normalize('NFD')}`, new Uint8Array([2]));
    await vfs.buildIndex(root);
    expect(vfs.size()).toBe(2);
    expect(vfs.readAssetBytes(file)?.bytes[0]).toBe(1);
    expect(vfs.readAssetBytes(file.normalize('NFD'))?.bytes[0]).toBe(2);
    expect(vfs.resolveAssetPath(file.toUpperCase())).toBeNull();
  });

  it('resolves mixed-case paths and encrypted fallbacks under contentRoot', async () => {
    const mem = new MemoryRuntimeFs();
    const manifest = makeManifest();
    mem.writeFileSync(
      `${manifest.game.contentRoot}/Audio/BGM/Town1.OGG`,
      new TextEncoder().encode('OggS'),
    );
    mem.writeFileSync(
      `${manifest.game.contentRoot}/img/pictures/Hero.RPGMVP`,
      new Uint8Array([0x52, 0x50, 0x47, 0x4d, 0x56, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x89]),
    );

    const dec = new RpgmAssetDecryptorImpl();
    const vfs = new CaseInsensitiveVfsImpl(dec, mem);
    await vfs.buildIndex(manifest.game.contentRoot);

    expect(vfs.resolveAssetPath('audio/bgm/town1.ogg?v=1')).toBe(
      `${manifest.game.contentRoot}/Audio/BGM/Town1.OGG`,
    );
    expect(vfs.resolveAssetPath('./img/pictures/hero.png')).toBe(
      `${manifest.game.contentRoot}/img/pictures/Hero.RPGMVP`,
    );
    expect(vfs.resolveAssetPath('../../secret.txt')).toBeNull();

    // Plain requests auto-decrypt; explicit .rpgmvp requests preserve RPGMV header for MV/MZ Decrypter
    const plainRead = vfs.readAssetBytes('img/pictures/Hero.png');
    expect(plainRead?.bytes[0]).toBe(0x89);
    const encRead = vfs.readAssetBytes('img/pictures/Hero.rpgmvp');
    expect(new TextDecoder().decode(encRead?.bytes.slice(0, 5))).toBe('RPGMV');
  });

  it('indexes typed directories without per-file stats and falls back only for unknown entries', async () => {
    const mem = new MemoryRuntimeFs();
    const root = makeManifest().game.contentRoot;
    const bytes = new TextEncoder().encode('asset');
    for (const file of ['js/rmmz_core.js', 'img/标题 Title.PNG', 'audio/Theme.OGG', 'data/System.json']) {
      mem.writeFileSync(`${root}/${file}`, bytes);
    }
    const stat = vi.spyOn(mem, 'statSync');
    const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), mem);
    await vfs.buildIndex(root);
    expect(vfs.statFallbacks).toBe(8);
    const reference = vfs.resolveAssetPath('IMG/%E6%A0%87%E9%A2%98%20title.png?v=2');
    expect(reference).toBe(`${root}/img/标题 Title.PNG`);
    const typed = vi.fn((path: string) => (mem.readDirSync(path) ?? []).map((name) => ({
      name, isFile: path !== root, isDirectory: path === root,
    })));
    Object.assign(mem, { readDirEntriesSync: typed });
    stat.mockClear();
    await vfs.buildIndex(root);
    expect(typed).toHaveBeenCalledTimes(5);
    expect(stat).not.toHaveBeenCalled();
    expect(vfs.size()).toBe(4);
    expect(vfs.resolveAssetPath('img/标题 title.png')).toBe(reference);
    expect(vfs.readAssetBytes('./AUDIO/theme.ogg#1')?.bytes).toEqual(bytes);
    expect(vfs.readAssetBytes('js/rmmz_core.js')?.bytes).toEqual(bytes);
    typed.mockImplementationOnce(() => [
      { name: '.', isDirectory: true, isFile: false }, { name: '..', isDirectory: true, isFile: false },
      { name: 'data', isDirectory: false, isFile: false },
    ]);
    await vfs.buildIndex(root);
    expect(stat).toHaveBeenCalledTimes(1);
    expect(vfs.statFallbacks).toBe(1);
    expect(vfs.size()).toBe(1);
    expect(vfs.readAssetBytes('DATA/system.json')?.bytes).toEqual(bytes);
    expect(vfs.resolveAssetPath('audio/theme.ogg')).toBeNull();
  });

  it('recovers interrupted replacements without resurrecting a deleted save', () => {
    const mem = new MemoryRuntimeFs();
    const path = 'sdmc:/saves/file';
    const old = 'sdmc:/saves/.nxrpg-save-txn/old/file';
    const tmp = 'sdmc:/saves/.nxrpg-save-txn/new/file';
    mem.writeFileSync(`${path}.nxrpg-new`, new Uint8Array([42]));
    const text = (p: string) => new TextDecoder().decode(mem.readFileSync(p) ?? new Uint8Array());
    mem.writeFileSync(old, new TextEncoder().encode('old'));
    mem.writeFileSync(tmp, new TextEncoder().encode('new'));
    recoverSaveSync(mem, path);
    expect(text(path)).toBe('old');
    expect(mem.statSync(tmp)).toBeNull();
    expect(mem.readFileSync(`${path}.nxrpg-new`)).toEqual(new Uint8Array([42]));
    writeFileAtomicSync(mem, path, 'committed');
    mem.writeFileSync(old, new TextEncoder().encode('old'));
    recoverSaveSync(mem, path);
    expect(text(path)).toBe('committed');
    mem.removeSync(path);
    recoverSaveSync(mem, path);
    expect(mem.statSync(path)).toBeNull();

    const manifest = makeManifest();
    new NwjsSandboxShimImpl(mem).install(manifest);
    const fs = (globalThis as any).require('fs');
    const save = `${manifest.game.savePath}/save`;
    mem.writeFileSync(`${save}/.nxrpg-save-txn/old/game.rmmzsave`, new Uint8Array([7]));
    expect(fs.readdirSync(`${manifest.game.contentRoot}/save`)).toEqual(['game.rmmzsave']);
    expect(fs.readFileSync(`${save}/game.rmmzsave`)).toEqual(new Uint8Array([7]));
    expect(() => fs.writeFileSync(`${save}/.NXRPG-SAVE-TXN/old/game.rmmzsave`, 'bad')).toThrow(/EACCES/);
  });

  it('persists localStorage atomically in saves/<id>/localstorage.json', async () => {
    const mem = new MemoryRuntimeFs();
    const manifest = makeManifest();
    const storage = new IsolatedSaveStorageImpl(mem);
    await storage.install(manifest);

    globalThis.localStorage.setItem('RPG File1', '{"gold":500}');
    expect(globalThis.localStorage.getItem('RPG File1')).toBe('{"gold":500}');

    const saved = mem.readFileSync(`${manifest.game.savePath}/localstorage.json`);
    expect(saved).not.toBeNull();
    expect(mem.readFileSync(`${manifest.game.savePath}/localstorage.json.tmp`)).toBeNull();

    // Re-install from disk verifies persistence
    const storage2 = new IsolatedSaveStorageImpl(mem);
    await storage2.install(manifest);
    expect(globalThis.localStorage.getItem('RPG File1')).toBe('{"gold":500}');
  });

  it('hides private storage at the MZ root and preserves encrypted fallback and font paths', async () => {
    const mem = new MemoryRuntimeFs();
    const root = 'sdmc:/game';
    const entries = [['audio/風.rpgmvo', 'f0.rpgmvo'], ['fonts/文字.ttf', 'f1.ttf']];
    mem.mkdirSync(`${root}/audio`);
    mem.mkdirSync(`${root}/fonts`);
    for (const [, alias] of entries) mem.writeFileSync(`${root}/.nxrpg-data/${alias}`, new Uint8Array([1]));
    mem.writeFileSync(`${root}/.nxrpg-paths.json`, new TextEncoder().encode(JSON.stringify({schemaVersion: 1, title: 'MZ', entries})));
    const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), mem);
    await vfs.buildIndex(root, root);
    expect(vfs.size()).toBe(2);
    expect(vfs.resolveAssetPath('audio/風.ogg')).toBe(`${root}/.nxrpg-data/f0.rpgmvo`);
    expect(vfs.fontPaths()).toEqual([`${root}/.nxrpg-data/f1.ttf`]);
    expect(vfs.directoryNames(root, mem.readDirSync(root)!)).toEqual(['audio', 'fonts']);
    expect(vfs.resolveAssetPath('.nxrpg-data/f1.ttf')).toBeNull();
    mem.removeSync(`${root}/.nxrpg-paths.json`);
    await expect(vfs.buildIndex(root, root)).rejects.toThrow('Missing');
  });

  it('mounts Unicode directories and keeps mapped legacy saves read-only', async () => {
    const mem = new MemoryRuntimeFs(), manifest = makeManifest();
    const { gamePath, contentRoot } = manifest.game;
    const write = (name: string, data: string) => mem.writeFileSync(`${gamePath}/${name}`, new TextEncoder().encode(data));
    mem.mkdirSync(`${contentRoot}/save`);
    mem.mkdirSync(`${gamePath}/.nxrpg-data/d0`);
    write('.nxrpg-data/f1.js', 'plugin');
    write('.nxrpg-data/f2.dat', 'legacy');
    const entries = [['www/插件', 'd0'], ['www/插件/かな.js', 'f1.js'], ['www/save/旧.dat', 'f2.dat']];
    const set = () => write('.nxrpg-paths.json', JSON.stringify({schemaVersion: 1, title: '标题', entries}));
    set();
    const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), mem);
    await vfs.buildIndex(contentRoot, gamePath);
    expect(vfs.resolveAssetPath(encodeURI('插件/かな.JS'))).toBe(`${gamePath}/.nxrpg-data/f1.js`);
    const sandbox = new NwjsSandboxShimImpl(mem, vfs);
    sandbox.install(manifest);
    const fs = (globalThis as any).require('fs');
    expect(fs.readdirSync('.')).toContain('插件');
    expect(fs.readdirSync('插件')).toEqual(['かな.js']);
    expect(fs.readFileSync('插件/かな.js', 'utf8')).toBe('plugin');
    expect(fs.readFileSync('save/旧.dat', 'utf8')).toBe('legacy');
    fs.writeFileSync('save/旧.dat', 'new');
    expect(fs.readFileSync('save/旧.dat', 'utf8')).toBe('new');
    expect(new TextDecoder().decode(mem.readFileSync(`${gamePath}/.nxrpg-data/f2.dat`)!)).toBe('legacy');
    entries.push(['www/foo', '../outside']);
    set();
    await expect(vfs.buildIndex(contentRoot, gamePath)).rejects.toThrow('path map');
  });

  it('isolates NW.js fs writes to saves/<id>/ while supporting CoW fallback from contentRoot/save', () => {
    const mem = new MemoryRuntimeFs();
    const manifest = makeManifest();
    mem.writeFileSync(
      `${manifest.game.contentRoot}/save/file1.rpgsave`,
      new TextEncoder().encode('legacy-save'),
    );

    const nwjs = new NwjsSandboxShimImpl(mem);
    nwjs.install(manifest);

    const req = (globalThis as any).require as (id: string) => any;
    const fs = req('fs');

    fs.writeFileSync('save/冒険🌙.dat', '中文 한글 𠮷');
    expect(fs.readFileSync('save/冒険🌙.dat', 'UTF-8')).toBe('中文 한글 𠮷');
    fs.writeFileSync('save/参数.ini', new Uint8Array([0x2d, 0x4e, 0x3c, 0xd8, 0x19, 0xdf]));
    expect(fs.readFileSync('save/参数.ini', 'utf16le')).toBe('中🌙');
    // Reads initial save from contentRoot/save via CoW fallback
    expect(fs.existsSync('save/file1.rpgsave')).toBe(true);
    expect(fs.readFileSync('save/file1.rpgsave', 'utf8')).toBe('legacy-save');

    // Writes go strictly to saves/<id>/save/ without mutating contentRoot
    fs.writeFileSync('save/file1.rpgsave', 'new-isolated-save');
    expect(fs.readFileSync('save/file1.rpgsave', 'utf8')).toBe('new-isolated-save');
    expect(
      new TextDecoder().decode(mem.readFileSync(`${manifest.game.contentRoot}/save/file1.rpgsave`)!),
    ).toBe('legacy-save');
    expect(
      new TextDecoder().decode(mem.readFileSync(`${manifest.game.savePath}/save/file1.rpgsave`)!),
    ).toBe('new-isolated-save');

    // Rejects writes outside save directory
    expect(() => fs.writeFileSync('data/System.json', '{}')).toThrow(/EROFS/);

    // Exposes NW.js App.argv, Window.get().showDevTools, and Clipboard for MV core/plugins
    const g = globalThis as any;
    expect(Array.isArray(g.nw.App.argv)).toBe(true);
    expect(g.nw.App.argv.length).toBe(0);
    expect(typeof g.nw.Window.get().showDevTools).toBe('function');
    const gui = req('nw.gui');
    expect(gui.process).toBe(g.process);
    expect(gui.process.versions['nw-flavor']).toBe('normal');
    const windowHandle = gui.Window.get();
    windowHandle.closeDevTools();
    windowHandle.closeDevTools();
    expect(windowHandle.isDevToolsOpen()).toBe(false);
    expect(() => req('child_process')).toThrow(/not available/);
    const originalPixi = g.PIXI;
    try {
      g.PIXI = undefined;
      expect(() => req('pixi.js')).toThrow(/not available/);
      const engine = { Texture: class Texture {} };
      g.PIXI = engine;
      expect(req('pixi.js')).toBe(engine);
      expect(new (req('pixi.js').Texture)()).toBeInstanceOf(engine.Texture);
    } finally {
      if (originalPixi === undefined) delete g.PIXI;
      else g.PIXI = originalPixi;
    }
    expect(typeof g.nw.Clipboard.get().get).toBe('function');
    const start = g.process.hrtime();
    const [seconds, nanoseconds] = g.process.hrtime(start);
    expect(seconds).toBeGreaterThanOrEqual(0);
    expect(nanoseconds).toBeGreaterThanOrEqual(0);
    expect(nanoseconds).toBeLessThan(1_000_000_000);
    expect(typeof g.process.hrtime.bigint()).toBe('bigint');

    // Both engines append filenames directly to a joined directory path.
    const path = req('path');
    const base = path.dirname(g.process.mainModule.filename);
    const directory = path.join(base, 'save/');
    expect(directory).toBe(`${manifest.game.contentRoot}/save/`);
    const configFile = `${directory}config.rpgsave`;
    fs.writeFileSync(configFile, 'config');
    expect(fs.readFileSync(configFile, 'utf8')).toBe('config');
    expect(mem.readFileSync(`${manifest.game.savePath}/save/config.rpgsave`)).not.toBeNull();
    expect(mem.readFileSync(configFile)).toBeNull();

    // MZ's backup rotation must work for both bundled saves and isolated rewrites.
    const mzConfig = `${directory}config.rmmzsave`;
    const backup = `${mzConfig}_`;
    mem.writeFileSync(mzConfig, new TextEncoder().encode('legacy config'));
    mem.writeFileSync(backup, new TextEncoder().encode('legacy backup'));
    const remove = vi.spyOn(mem, 'removeSync');
    fs.unlinkSync(backup);
    expect(remove).not.toHaveBeenCalled();
    remove.mockRestore();
    fs.renameSync(mzConfig, backup);
    expect(fs.readFileSync(backup, 'utf8')).toBe('legacy config');
    fs.writeFileSync(mzConfig, 'isolated config');
    fs.unlinkSync(backup);
    fs.renameSync(mzConfig, backup);
    expect(fs.readFileSync(backup, 'utf8')).toBe('isolated config');
    expect(fs.readFileSync(mzConfig, 'utf8')).toBe('legacy config');
    expect(() => fs.renameSync(backup, `${base}/data/System.json`)).toThrow(/EROFS/);
  });

  it('bridges webgl -> webgl2 on primary screen and keeps secondary canvases offscreen', () => {
    const mem = new MemoryRuntimeFs();
    const manifest = makeManifest();
    const dec = new RpgmAssetDecryptorImpl();
    const vfs = new CaseInsensitiveVfsImpl(dec, mem);

    const g = globalThis as any;
    const prevScreen = g.screen;
    const prevOffscreen = g.OffscreenCanvas;

    const webglCalls: string[] = [];
    const texCalls: any[] = [];
    const viewport = vi.fn();
    const scissor = vi.fn();
    const fakeGl = {
      isWebGL2: true,
      drawingBufferWidth: 1280,
      drawingBufferHeight: 720,
      FRAMEBUFFER: 0x8d40,
      READ_FRAMEBUFFER: 0x8ca8,
      DRAW_FRAMEBUFFER: 0x8ca9,
      bindFramebuffer: vi.fn(),
      viewport,
      scissor,
      texImage2D(...args: any[]) {
        texCalls.push(['texImage2D', ...args]);
      },
      texSubImage2D(...args: any[]) {
        texCalls.push(['texSubImage2D', ...args]);
      },
    };
    g.screen = {
      width: 1280,
      height: 720,
      getContext(id: string) {
        webglCalls.push(id);
        return id === 'webgl2' ? fakeGl : null;
      },
    };
    g.OffscreenCanvas = class {
      constructor(public width: number, public height: number) {}
      getContext(id: string) {
        return { isOffscreen2d: id === '2d' };
      }
    };

    try {
      const dom = new DomShimControllerImpl(vfs);
      dom.install(manifest);

      // Probe canvas (e.g. Graphics.hasWebGL()) must NOT prevent #GameCanvas from claiming primary WebGL2
      const probeCanvas = g.document.createElement('canvas');
      expect(probeCanvas.getContext('webgl')).toBe(fakeGl);

      const primaryCanvas = g.document.createElement('canvas');
      primaryCanvas.id = 'GameCanvas';
      const gl = primaryCanvas.getContext('webgl');
      expect(gl).toBe(fakeGl);
      expect([primaryCanvas.width, primaryCanvas.height]).toEqual([816, 624]);
      manifest.video.integerScale = true;
      expect(primaryCanvas.getBoundingClientRect()).toMatchObject({ left: 169, top: 0, width: 942, height: 720 });
      expect(primaryCanvas.offsetLeft).toBe(169);
      manifest.video.integerScale = false;
      gl.viewport(0, 0, 816, 624);
      expect(viewport).toHaveBeenLastCalledWith(169, 0, 942, 720);
      gl.scissor(20, 30, 200, 100);
      expect(scissor).toHaveBeenLastCalledWith(192, 35, 231, 115);

      gl.bindFramebuffer(gl.FRAMEBUFFER, {});
      gl.viewport(0, 0, 256, 128);
      gl.scissor(2, 3, 24, 32);
      expect(viewport).toHaveBeenLastCalledWith(0, 0, 256, 128);
      expect(scissor).toHaveBeenLastCalledWith(2, 3, 24, 32);
      gl.bindFramebuffer(gl.DRAW_FRAMEBUFFER, null);
      gl.bindFramebuffer(gl.READ_FRAMEBUFFER, {});
      primaryCanvas.width = 640;
      primaryCanvas.height = 480;
      gl.viewport(0, 0, 640, 480);
      expect(viewport).toHaveBeenLastCalledWith(160, 0, 960, 720);
      expect(webglCalls).toEqual(['webgl2', 'webgl2']);

      // Subsequent canvases do NOT touch screen.getContext('2d')
      const bitmapCanvas = g.document.createElement('canvas');
      const ctx2d = bitmapCanvas.getContext('2d');
      // 2d contexts come back wrapped: drawImage/createPattern unwrap
      // ShimCanvas/ShimImage sources for Skia (see dom/index.ts wrap2dContext).
      // The fake OffscreenCanvas ctx has no drawImage, so only the marker applies.
      expect(ctx2d.isOffscreen2d).toBe(true);
      expect(ctx2d.__nxrpgUnwrapped).toBe(true);
      expect(webglCalls).toEqual(['webgl2', 'webgl2']);

      // WebGL2 texImage2D (6 args) / texSubImage2D (9 args) must unwrap ShimCanvas
      gl.texImage2D(0, 0, 0, 0, 0, bitmapCanvas);
      expect(texCalls[0][6]).toBe(bitmapCanvas.ensureNativeSurface());
      gl.texSubImage2D(0, 0, 0, 0, 0, 0, 0, 0, bitmapCanvas);
      expect(texCalls[1][9]).toBe(bitmapCanvas.ensureNativeSurface());
    } finally {
      g.screen = prevScreen;
      g.OffscreenCanvas = prevOffscreen;
    }
  });

  it('trims MV gauge gradient colors without masking invalid stops or replacing the gradient', () => {
    class Gradient {
      stops: [number, string][] = [];
      addColorStop(offset: number, color: string) {
        if (offset < 0 || offset > 1) throw new RangeError('offset');
        if (!/^#[a-f0-9]{6}$/i.test(color)) throw new SyntaxError('color');
        this.stops.push([offset, color]);
      }
    }
    vi.stubGlobal('CanvasGradient', Gradient);
    vi.stubGlobal('OffscreenCanvas', class {
      getContext() { return { createLinearGradient: () => new Gradient() }; }
    });
    try {
      const dom = new DomShimControllerImpl(new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), new MemoryRuntimeFs()));
      dom.install(makeManifest());
      const installed = Gradient.prototype.addColorStop;
      dom.install(makeManifest());
      expect(Gradient.prototype.addColorStop).toBe(installed);
      const ctx = document.createElement('canvas').getContext('2d')!;
      const gradient = ctx.createLinearGradient(0, 0, 80, 0);
      gradient.addColorStop(0, '#66CCFF\t');
      gradient.addColorStop(0.5, ' \n#123456\r');
      gradient.addColorStop(1, '#FFFFFF');
      expect(gradient).toBeInstanceOf(Gradient);
      expect(gradient).toHaveProperty('stops', [[0, '#66CCFF'], [0.5, '#123456'], [1, '#FFFFFF']]);
      expect(() => gradient.addColorStop(0, '#66 CCFF')).toThrow(SyntaxError);
      expect(() => gradient.addColorStop(2, '#66CCFF\t')).toThrow(RangeError);
    } finally {
      vi.unstubAllGlobals();
    }
  });

  it('presents Canvas2D at a centered scale while keeping the logical canvas size', () => {
    const manifest = makeManifest();
    manifest.coreOptions!.mvz!.renderer = 'canvas2d';
    const dom = new DomShimControllerImpl(new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), new MemoryRuntimeFs()));
    const screenContext = { fillRect: vi.fn(), drawImage: vi.fn() };
    const offscreenContext = {};
    const OffscreenCanvas = class { getContext() { return offscreenContext; } };
    const requestAnimationFrame = vi.fn();
    vi.stubGlobal('screen', { width: 1280, height: 720, getContext: () => screenContext });
    vi.stubGlobal('OffscreenCanvas', OffscreenCanvas);
    vi.stubGlobal('requestAnimationFrame', requestAnimationFrame);
    try {
      dom.install(manifest);
      const canvas = (globalThis as any).document.createElement('canvas');
      canvas.id = 'GameCanvas';
      canvas.width = 640;
      canvas.height = 480;
      expect(canvas.getContext('2d')).toBe(offscreenContext);
      expect(canvas.getContext('2d')).toBe(offscreenContext);
      expect(requestAnimationFrame).toHaveBeenCalledTimes(1);
      requestAnimationFrame.mock.calls[0][0]();
      expect(screenContext.drawImage).toHaveBeenCalledWith(expect.any(OffscreenCanvas), 160, 0, 960, 720);
      expect([canvas.width, canvas.height]).toEqual([640, 480]);
    } finally {
      vi.unstubAllGlobals();
    }
  });

  it('provides document nodes, inert documents and independent deep clones for MV DOM probes', () => {
    const dom = new DomShimControllerImpl(new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), new MemoryRuntimeFs()));
    dom.install(makeManifest());
    const doc = (globalThis as any).document;
    expect([doc.nodeType, doc.nodeName, doc.documentElement.nodeName]).toEqual([9, '#document', 'HTML']);
    expect(doc.ownerDocument).toBeNull();
    expect(doc.body.ownerDocument).toBe(doc);
    expect(doc.defaultView).toBe(globalThis);
    expect(doc.createComment('x').nodeType).toBe(8);
    const fragment = doc.createDocumentFragment();
    const div = fragment.appendChild(doc.createElement('div'));
    const input = div.appendChild(doc.createElement('input'));
    input.setAttribute('checked', 'checked');
    const fn = vi.fn();
    input.addEventListener('change', fn);
    const copy = div.cloneNode(true).cloneNode(true);
    expect(div.cloneNode().lastChild).toBeNull();
    expect(copy.lastChild.checked).toBe(true);
    expect(copy.lastChild.parentNode).toBe(copy);
    expect(copy.lastChild.ownerDocument).toBe(doc);
    copy.lastChild.setAttribute('id', 'new');
    expect(input.id).toBe('');
    copy.lastChild.dispatchEvent({ type: 'change' });
    expect(fn).not.toHaveBeenCalled();
    div.innerHTML = '<textarea>x</textarea>';
    expect(div.cloneNode(true).lastChild.defaultValue).toBe('x');
    const other = doc.implementation.createHTMLDocument('test');
    expect(other.defaultView).toBeNull();
    expect(other.body.ownerDocument).toBe(other);
    other.body.innerHTML = '<form></form><form></form>';
    expect(other.body.childNodes).toHaveLength(2);
    expect(doc.body.childNodes).toHaveLength(0);
    expect(other.createElement('canvas').ownerDocument).toBe(other);
  });

  it('converts 134119 UTF-16 units without overflowing the V8 stack', () => {
    const original = Function.prototype.apply;
    const dom = new DomShimControllerImpl(new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), new MemoryRuntimeFs()));
    dom.install(makeManifest());
    const units = new Uint16Array(134119).fill(0x4e2d);
    units.set([0xd83d, 0xde00], 8191);
    const expected = '中'.repeat(8191) + '😀' + '中'.repeat(units.length - 8193);
    expect(String.fromCharCode.apply(null, units as any)).toBe(expected);
    expect(String.fromCharCode.apply(null, [...units])).toBe(expected);
    expect(String.fromCharCode.apply(null, [0, -1])).toBe('\0\uffff');
    expect(Function.prototype.apply).toBe(original);
  });

  it('supports synchronous plugins, abort, reuse, blob and missing fonts', async () => {
    const mem = new MemoryRuntimeFs();
    const manifest = makeManifest();
    mem.writeFileSync(`${manifest.game.contentRoot}/Data/Test.json`, new TextEncoder().encode('[42]'));
    const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), mem);
    await vfs.buildIndex(manifest.game.contentRoot);
    vi.stubGlobal('XMLHttpRequest', globalThis.XMLHttpRequest);
    vi.stubGlobal('fetch', globalThis.fetch);
    vi.stubGlobal('FontFace', undefined);
    try {
      vfs.installNetworkInterceptors();
      const xhr = new XMLHttpRequest();
      const events: string[] = [];
      xhr.onload = e => { expect(e.target).toBe(xhr); events.push(e.type); };
      xhr.onabort = e => events.push(e.type);
      xhr.open('GET', 'data/test.json', false);
      xhr.responseType = 'json';
      xhr.send();
      expect(xhr.response).toEqual([42]);
      xhr.open('GET', 'data/test.json');
      xhr.send();
      xhr.abort();
      xhr.open('GET', 'gone');
      xhr.send();
      xhr.open('GET', 'data/test.json');
      xhr.responseType = 'blob';
      xhr.send();
      expect(xhr.response).toBeNull();
      await Promise.resolve();
      expect(await xhr.response.text()).toBe('[42]');
      expect(events).toEqual(['load', 'abort', 'load']);
      new DomShimControllerImpl(vfs).install(manifest);
      const font = new FontFace('Missing', 'url(missing.ttf)');
      expect((await font.load()).status).toBe('loaded');
    } finally { vi.unstubAllGlobals(); }
  });

  it('delivers script errors with the element target and loads plugins before onload', async () => {
    const mem = new MemoryRuntimeFs();
    const manifest = makeManifest();
    const root = manifest.game.contentRoot;
    const put = (path: string, text: string) => mem.writeFileSync(`${root}/${path}`, new TextEncoder().encode(text));
    put('index.html', '<link rel="stylesheet" href="fonts/gamefont.css"><script src="js/main.js"></script>');
    put('fonts/gamefont.css', '@font-face { font-family: GameFont; src: url("test.otf"); }');
    const header = '/* plugin header */\n'.repeat(4096);
    put('js/plugin.js', `${header}
      const nested = document.createElement('script');
      nested.src = 'js/nested.js';
      document.body.appendChild(nested);
    `);
    put('js/nested.js', '/* WAY header */\n"use strict";\nvar WAYModuleLoader = { ok: true };\nglobalThis.__pluginLoaded = true;');
    put('js/main.js', `
      const scripts = document.getElementsByTagName('script');
      globalThis.__lastScriptSrc = scripts[scripts.length - 1]?.src ?? '';
      const plugin = document.createElement('script');
      plugin.src = 'js/plugin.js';
      document.body.appendChild(plugin);
      const missing = document.createElement('script');
      missing.src = 'js/missing.js';
      missing._url = missing.src;
      missing.onerror = e => { globalThis.__missingUrl = e.target._url; };
      document.body.appendChild(missing);
      window.onload = () => {
        globalThis.__loadedBeforeOnload = globalThis.__pluginLoaded;
        globalThis.__wayGlobalSeen = typeof WAYModuleLoader === 'object' && WAYModuleLoader.ok === true;
      };
    `);
    const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), mem);
    await vfs.buildIndex(root);
    const log: string[] = [];
    const dom = new DomShimControllerImpl(vfs, undefined, line => log.push(line));
    dom.install(manifest);
    await dom.evaluateIndexHtmlScripts('index.html');
    expect(log.filter(line => line.startsWith('[INFO]'))).toEqual([
      '[INFO] evaluating dynamic script js/plugin.js remaining=2',
      '[INFO] evaluating dynamic script js/nested.js remaining=1',
      '[INFO] dispatching page load pendingScripts=0',
      '[INFO] page load handlers returned',
    ]);
    expect((globalThis as any).__loadedBeforeOnload).toBe(true);
    expect((globalThis as any).__wayGlobalSeen).toBe(true);
    expect((globalThis as any).__missingUrl).toBe('js/missing.js');
    expect((globalThis as any).__lastScriptSrc).toBe('js/main.js');
    expect((globalThis as any).document.fonts.check('10px "GameFont"')).toBe(true);
  });

  it('aborts startup after a timed out plugin without starting a partial game', async () => {
    const mem = new MemoryRuntimeFs();
    const manifest = makeManifest();
    const root = manifest.game.contentRoot;
    const put = (name: string, code: string) => mem.writeFileSync(`${root}/${name}`, new TextEncoder().encode(code));
    put('index.html', '<script src="main.js"></script>');
    put('main.js', `for (const src of ['stuck.js', 'later.js']) {
      const s = document.createElement('script'); s.src = src; document.body.appendChild(s);
    }`);
    put('stuck.js', 'throw new Error("timer should interrupt first")');
    put('later.js', 'globalThis.__partialBoot = true');
    const onload = vi.fn();
    const runStartupScript = vi.fn((fn: () => void) => {
      if (document.currentScript?.getAttribute('src') === 'stuck.js' ||
          (document.currentScript as HTMLScriptElement)?.src === 'stuck.js') return false;
      fn();
      return true;
    });
    vi.stubGlobal('Switch', { runStartupScript });
    vi.stubGlobal('onload', onload);
    try {
      const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), mem);
      await vfs.buildIndex(root);
      const dom = new DomShimControllerImpl(vfs);
      dom.install(manifest);
      await expect(dom.evaluateIndexHtmlScripts('index.html')).rejects.toThrow('timed out after 30s: stuck.js');
      expect(runStartupScript).toHaveBeenCalledTimes(2);
      expect(document.currentScript).toBeNull();
      expect((globalThis as any).__partialBoot).toBeUndefined();
      expect(onload).not.toHaveBeenCalled();
    } finally {
      vi.unstubAllGlobals();
    }
  });

  it('uses nx.js physical button indices for L+R+PLUS', () => {
    const buttons = Array.from({ length: 16 }, () => ({ pressed: false }));
    buttons[4].pressed = true; // L
    buttons[5].pressed = true; // R
    buttons[10].pressed = true; // LSTICK
    expect(isExitComboPressed(buttons, ['L', 'R', 'PLUS'])).toBe(false);
    buttons[9].pressed = true; // PLUS
    expect(isExitComboPressed(buttons, ['L', 'R', 'PLUS'])).toBe(true);
    expect(isExitComboPressed(buttons, ['PLUS', 'PLUS'])).toBe(false);
    expect(isExitComboPressed(buttons, ['L', 'PLUS'])).toBe(true);
    expect(isExitComboPressed(buttons, ['L', 'UNKNOWN'])).toBe(false);
  });

  it.each([
    { combo: ['L', 'R', 'PLUS'], first: 4, second: 5, last: 9 },
    { combo: ['ZL', 'ZR', 'MINUS'], first: 6, second: 7, last: 8 },
    { combo: ['ZL', 'ZR', 'MINUS', 'ZL'], first: 6, second: 7, last: 8 },
    { combo: ['PLUS', 'PLUS'], first: 4, second: 5, last: 9 },
    { combo: ['PLUS', 'UNKNOWN'], first: 4, second: 5, last: 9 },
  ])('blocks native Plus exit and honors the configured chord ($combo)', ({ combo, first, second, last }) => {
    const manifest = makeManifest();
    manifest.runtime.enableTouch = false;
    // Exercise the runtime boundary: old/edited JSON can violate the TS shape.
    Object.assign(manifest.input, { exitCombo: combo });
    const bridge = new SwitchInputBridgeImpl();
    const onExitRequested = vi.fn();
    const windowEvents = new EventTarget();
    const buttons = Array.from({ length: 16 }, () => ({ pressed: false }));
    const getGamepads = vi.fn(() => [{ connected: true, axes: [0, 0], buttons }]);
    vi.useFakeTimers();
    vi.stubGlobal('navigator', { getGamepads });
    vi.stubGlobal('addEventListener', windowEvents.addEventListener.bind(windowEvents));
    vi.stubGlobal('removeEventListener', windowEvents.removeEventListener.bind(windowEvents));
    vi.stubGlobal('requestAnimationFrame', (callback: () => void) => setTimeout(callback, 16));
    vi.stubGlobal('cancelAnimationFrame', (id: ReturnType<typeof setTimeout>) => clearTimeout(id));

    try {
      bridge.blockNativePlusExit();
      expect(windowEvents.dispatchEvent(new Event('beforeunload', { cancelable: true }))).toBe(false);
      bridge.install(manifest, onExitRequested);
      buttons[9].pressed = true;
      // nx.js dispatches beforeunload for a Plus press before it runs animation callbacks.
      expect(windowEvents.dispatchEvent(new Event('beforeunload', { cancelable: true }))).toBe(false);
      vi.advanceTimersByTime(16);
      expect(onExitRequested).not.toHaveBeenCalled();
      buttons[9].pressed = false;

      buttons[first].pressed = true;
      buttons[last].pressed = true;
      vi.advanceTimersByTime(16);
      expect(onExitRequested).not.toHaveBeenCalled();
      buttons[second].pressed = true;
      vi.advanceTimersByTime(16);
      expect(onExitRequested).toHaveBeenCalledTimes(1);

      const polledFrames = getGamepads.mock.calls.length;
      vi.advanceTimersByTime(48);
      expect(getGamepads).toHaveBeenCalledTimes(polledFrames);
      expect(windowEvents.dispatchEvent(new Event('beforeunload', { cancelable: true }))).toBe(true);
    } finally {
      bridge.dispose();
      vi.unstubAllGlobals();
      vi.useRealTimers();
    }
  });

  it.each(['rmmv', 'rmmz'] as const)('routes per-game keyboard actions once per edge on %s', engine => {
    const m = makeManifest(); m.game.engine = engine;
    m.input.keyboard = { ZR: 'K', MINUS: '4', LSTICK: 'M', RSTICK: 'Tab', A: '9', ZL: '8', PLUS: '1' };
    const buttons = Array.from({length: 16}, () => ({ pressed: false }));
    const pad = { connected: true, axes: [0, 0], buttons };
    const keys = vi.fn(), exit = vi.fn(); const bridge = new SwitchInputBridgeImpl();
    vi.useFakeTimers();
    vi.stubGlobal('document', { dispatchEvent: keys });
    vi.stubGlobal('navigator', { getGamepads: () => [pad] });
    vi.stubGlobal('requestAnimationFrame', (fn: () => void) => setTimeout(fn, 16));
    vi.stubGlobal('cancelAnimationFrame', clearTimeout);
    try {
      bridge.install(m, exit);
      for (const [index, code] of [[7,75],[8,52],[10,77],[11,9],[6,17],[1,13]]) {
        keys.mockClear(); buttons[index].pressed = true; vi.advanceTimersByTime(48);
        buttons[index].pressed = false; vi.advanceTimersByTime(16);
        expect(keys.mock.calls.map(([e]) => [e.type, e.keyCode])).toEqual([['keydown', code], ['keyup', code]]);
      }
      buttons[7].pressed = true; vi.advanceTimersByTime(16); pad.connected = false; vi.advanceTimersByTime(16);
      expect(keys.mock.lastCall?.[0]).toMatchObject({ type: 'keyup', keyCode: 75 });
      pad.connected = true; buttons[7].pressed = false;
      for (const i of [4, 5, 9]) buttons[i].pressed = true;
      vi.advanceTimersByTime(16); expect(exit).toHaveBeenCalledOnce();
    } finally { bridge.dispose(); vi.unstubAllGlobals(); vi.useRealTimers(); }
  });

  it.each([
    { label: 'defaults', swap: false, overrides: {}, remapped: false },
    { label: 'swap A/B', swap: true, overrides: {}, remapped: false },
    { label: 'invalid menu', swap: false, overrides: { menu: 'toString' }, remapped: false },
    { label: 'remapped', swap: false, overrides: { menu: 'ZR', pageUp: 'ZL', pageDown: 'RSTICK', auxiliary: 'MINUS' }, remapped: true },
  ])('routes physical buttons through one input path ($label)', ({ swap, overrides, remapped }) => {
    const manifest = makeManifest();
    manifest.runtime.enableTouch = false;
    Object.assign(manifest.input, overrides, { swapConfirmCancel: swap });
    const bridge = new SwitchInputBridgeImpl();
    const buttons = Array.from({ length: 16 }, () => ({ pressed: false }));
    const pad = { connected: true, axes: [0, 0], buttons };
    const dispatchEvent = vi.fn();
    const nativePoll = vi.fn();
    const input = { _pollGamepads: nativePoll };
    vi.useFakeTimers();
    vi.stubGlobal('navigator', { getGamepads: () => [null, pad] });
    vi.stubGlobal('document', { dispatchEvent });
    vi.stubGlobal('Input', input);
    vi.stubGlobal('requestAnimationFrame', (callback: () => void) => setTimeout(callback, 16));
    vi.stubGlobal('cancelAnimationFrame', (id: ReturnType<typeof setTimeout>) => clearTimeout(id));

    try {
      bridge.install(manifest, vi.fn());
      input._pollGamepads();
      expect(nativePoll).not.toHaveBeenCalled();

      const mappings = [
        [0, swap ? 'Enter' : 'Escape'], // Switch B
        [1, swap ? 'Escape' : 'Enter'], // Switch A
        [remapped ? 7 : 3, 'Escape'], // ZR or default X opens the menu
        [remapped ? 6 : 4, 'PageUp'],
        [remapped ? 11 : 5, 'PageDown'],
        [remapped ? 8 : 2, 'Shift'],
        [12, 'ArrowUp'], [13, 'ArrowDown'], [14, 'ArrowLeft'], [15, 'ArrowRight'],
      ] as const;
      for (const [index, key] of mappings) {
        dispatchEvent.mockClear();
        buttons[index].pressed = true;
        vi.advanceTimersByTime(32);
        buttons[index].pressed = false;
        vi.advanceTimersByTime(16);
        expect(dispatchEvent.mock.calls.map(([event]) => [event.type, event.key])).toEqual([
          ['keydown', key], ['keyup', key],
        ]);
      }
      if (remapped) {
        dispatchEvent.mockClear();
        for (const index of [2, 3, 4, 5]) buttons[index].pressed = true;
        vi.advanceTimersByTime(16);
        for (const index of [2, 3, 4, 5]) buttons[index].pressed = false;
        vi.advanceTimersByTime(16);
        expect(dispatchEvent).not.toHaveBeenCalled();
      }
      const sampleGameFrame = vi.fn();
      const readInput = () => sampleGameFrame(dispatchEvent.mock.lastCall?.[0]);
      pad.axes[0] = -1;
      requestAnimationFrame(readInput);
      vi.advanceTimersByTime(16);
      expect(sampleGameFrame).toHaveBeenLastCalledWith(expect.objectContaining({ type: 'keydown', key: 'ArrowLeft' }));
      pad.connected = false;
      requestAnimationFrame(readInput);
      vi.advanceTimersByTime(16);
      expect(sampleGameFrame).toHaveBeenLastCalledWith(expect.objectContaining({ type: 'keyup', key: 'ArrowLeft' }));
    } finally {
      bridge.dispose();
      vi.unstubAllGlobals();
      vi.useRealTimers();
    }
  });

  it.each(['rmmv', 'rmmz'] as const)('orders local fonts before the shared fallback for %s', async engine => {
    const mem = new MemoryRuntimeFs();
    const mf = makeManifest();
    mf.game.engine = engine;
    mf.coreOptions!.mvz!.pretendNwjs = false;
    mf.assets.fallbackFontPath = 'sdmc:/switch/nx.rpg/fonts/shared.ttc';
    mem.writeFileSync(DEFAULT_MANIFEST_PATH, new TextEncoder().encode(JSON.stringify(mf)));
    mem.writeFileSync(`${mf.game.contentRoot}/index.html`, new TextEncoder().encode('<script src="js/main.js"></script>'));
    mem.writeFileSync(`${mf.game.contentRoot}/js/main.js`, new TextEncoder().encode('// boot'));
    for (const rel of ['Fonts/Z.ttf', 'Fonts/a.OTF', 'Fonts/readme.txt', 'data/other.ttf']) {
      mem.writeFileSync(`${mf.game.contentRoot}/${rel}`, new Uint8Array([1]));
    }
    mem.writeFileSync(mf.assets.fallbackFontPath, new Uint8Array([2]));
    const addGameFontFallback = vi.fn();
    vi.stubGlobal('Switch', { addGameFontFallback });
    vi.stubGlobal('onload', undefined);
    vi.stubGlobal('fetch', globalThis.fetch);
    vi.stubGlobal('XMLHttpRequest', globalThis.XMLHttpRequest);
    vi.stubGlobal('requestAnimationFrame', () => 1);
    vi.stubGlobal('cancelAnimationFrame', vi.fn());
    vi.stubGlobal('localStorage', undefined);
    try {
      const app = new MvzBootstrapImpl(mem);
      await app.boot();
      expect(addGameFontFallback.mock.calls.map(c => c[0])).toEqual(['', 'a.OTF', 'Z.ttf', 'shared.ttc']);
      expect(addGameFontFallback.mock.calls.every(c => c[2] === (engine === 'rmmz'))).toBe(true);
      await app.shutdownAndReturn().catch(() => {});
    } finally { vi.unstubAllGlobals(); }
  });

  it('keeps the original SceneManager failure when returning after a script error', async () => {
    const fs = new MemoryRuntimeFs();
    const manifest = makeManifest();
    manifest.coreOptions!.mvz!.pretendNwjs = false;
    const log: string[] = [];
    Object.assign(fs, { appendFileSync: (path: string, bytes: Uint8Array) => {
      if (path === manifest.logPath) log.push(new TextDecoder().decode(bytes));
    } });
    fs.writeFileSync(DEFAULT_MANIFEST_PATH, new TextEncoder().encode(JSON.stringify(manifest)));
    fs.writeFileSync(`${manifest.game.contentRoot}/index.html`, new TextEncoder().encode('<script src="js/main.js"></script>'));
    fs.writeFileSync(`${manifest.game.contentRoot}/js/main.js`, new TextEncoder().encode('// Test game entry'));
    const handler = vi.fn();
    vi.stubGlobal('SceneManager', { catchException: handler });
    vi.stubGlobal('onload', undefined);
    vi.stubGlobal('requestAnimationFrame', () => 1);
    vi.stubGlobal('cancelAnimationFrame', vi.fn());
    vi.stubGlobal('fetch', globalThis.fetch);
    vi.stubGlobal('XMLHttpRequest', globalThis.XMLHttpRequest);
    vi.stubGlobal('localStorage', undefined);
    const consoleError = vi.spyOn(console, 'error').mockImplementation(() => {});
    try {
      const app = new MvzBootstrapImpl(fs);
      await app.boot();
      const error = new SyntaxError('invalid color [gauge]');
      (globalThis as any).SceneManager.catchException(error);
      expect(handler).toHaveBeenCalledWith(error);
      await expect(app.shutdownAndReturn()).rejects.toThrow('nxjs-mvz exited');
      expect(log.join('')).not.toContain('clean exit');
      expect(log.at(-1)).toBe('[nx.rpg][FATAL][core=nxjs-mvz][game=mv-demo-123456][code=JS_ERR] SyntaxError: invalid color [gauge]\n');
    } finally {
      consoleError.mockRestore();
      vi.unstubAllGlobals();
    }
  });

  it('drives nx.js VirtualKeyboard EventTarget for openSoftwareKeyboard', async () => {
    const g = globalThis as any;
    const prevDesc = Object.getOwnPropertyDescriptor(g, 'navigator');
    const listeners = new Map<string, Array<() => void>>();
    const mockKbd = {
      value: '',
      maxLength: 0,
      boundingRect: { width: 0, height: 0 },
      addEventListener(type: string, fn: () => void) {
        const arr = listeners.get(type) ?? [];
        arr.push(fn);
        listeners.set(type, arr);
      },
      removeEventListener(type: string, fn: () => void) {
        listeners.set(
          type,
          (listeners.get(type) ?? []).filter((f) => f !== fn),
        );
      },
      show() {
        mockKbd.boundingRect.width = 1280;
        for (const fn of listeners.get('geometrychange') ?? []) fn();
        mockKbd.value = '勇者小明';
        for (const fn of listeners.get('submit') ?? []) fn();
      },
    };
    Object.defineProperty(g, 'navigator', {
      value: { virtualKeyboard: mockKbd },
      configurable: true,
    });
    try {
      const bridge = new SwitchInputBridgeImpl();
      const entered = await bridge.openSoftwareKeyboard('Hero', 8);
      expect(entered).toBe('勇者小明');
      expect(mockKbd.maxLength).toBe(8);
    } finally {
      if (prevDesc) {
        Object.defineProperty(g, 'navigator', prevDesc);
      } else {
        delete g.navigator;
      }
    }
  });

  it('installs global location, history, navigator, and webkitAudioContext for MV/MZ scripts', () => {
    const g = globalThis as any;
    const prevLoc = g.location;
    const prevHist = g.history;
    const prevWebkitAudio = g.webkitAudioContext;
    const prevAudio = g.AudioContext;
    delete g.location;
    delete g.history;
    delete g.webkitAudioContext;
    g.AudioContext = function MockAudioContext() {};

    try {
      const mem = new MemoryRuntimeFs();
      const manifest = makeManifest();
      const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), mem);
      const dom = new DomShimControllerImpl(vfs);
      dom.install(manifest);

      expect(g.location).toBeDefined();
      expect(g.location.search).toBe('');
      expect(typeof g.location.reload).toBe('function');
      expect(g.document.location).toBe(g.location);
      expect(g.history).toBeDefined();
      expect(typeof g.history.replaceState).toBe('function');
      expect(g.webkitAudioContext).toBe(g.AudioContext);

      const txt = g.document.createTextNode('.');
      expect(txt.nodeType).toBe(3);
      expect(txt.textContent).toBe('.');
      const div = g.document.createElement('div');
      div.id = 'GameDiv';
      div.appendChild(txt);
      g.document.body.appendChild(div);
      expect(div.firstChild).toBe(txt);
      expect(g.document.body.getElementsByTagName('*')).toContain(div);
      expect(g.document.getElementById('GameDiv')).toBe(div);
      expect(g.document.getElementsByTagName('head').item(0)).toBe(g.document.head);

      const audio = g.document.createElement('audio');
      expect(audio.canPlayType('audio/ogg')).toBe('probably');
      expect(audio.canPlayType('audio/mp4')).toBe('probably');
      const vid = g.document.createElement('video');
      expect(typeof vid.play).toBe('function');

      const style = g.document.createElement('style');
      style.sheet.insertRule('@font-face { font-family: "GameFont"; src: url("fonts/missing.ttf"); }', 0);
      expect(g.document.fonts.check('10px "GameFont"')).toBe(true);
      expect(g.top).toBe(g);
      expect(g.document.hasFocus()).toBe(true);
      expect(g.document.documentElement.clientWidth).toBe(1280);
    } finally {
      g.location = prevLoc;
      g.history = prevHist;
      g.webkitAudioContext = prevWebkitAudio;
      g.AudioContext = prevAudio;
    }
  });
});

it('uses stick hysteresis without sending Shift or changing D-pad dash policy', () => {
  const m = makeManifest(); m.input.analogDash = true;
  const buttons = Array.from({length:16}, () => ({pressed:false}));
  const pad = {connected:true, axes:[0,0], buttons};
  const keys = vi.fn(), bridge = new SwitchInputBridgeImpl();
  const Input = { isPressed: (_: string) => false }, ConfigManager = { alwaysDash:true };
  const dash = function() {
    var shift = Input.isPressed('shift');
    if (ConfigManager.alwaysDash) { return !shift; } else { return shift; }
  };
  const player = { isDashButtonPressed: dash };
  vi.useFakeTimers();
  vi.stubGlobal('Game_Player', {prototype:player}); vi.stubGlobal('$gamePlayer', player);
  vi.stubGlobal('Input', Input); vi.stubGlobal('navigator', {getGamepads: () => [pad]});
  vi.stubGlobal('document',{ dispatchEvent:keys });
  vi.stubGlobal('requestAnimationFrame',(fn:()=>void)=>setTimeout(fn,16));
  vi.stubGlobal('cancelAnimationFrame',clearTimeout);
  try {
    bridge.install(m, vi.fn());
    const move = (x:number) => { pad.axes[0]=x; vi.advanceTimersByTime(16); return player.isDashButtonPressed(); };
    expect([move(.4),move(.85),move(.75),move(.6)]).toEqual([false,true,true,false]);
    buttons[15].pressed=true; expect(move(.4)).toBe(true);
    buttons[15].pressed=false; pad.connected=false; expect(move(.4)).toBe(true);
    expect(keys.mock.calls.map(([e])=>e.keyCode)).toEqual([39,39]);
    bridge.dispose(); expect(player.isDashButtonPressed).toBe(dash);
  } finally { bridge.dispose();vi.unstubAllGlobals();vi.useRealTimers(); }
});

it('bounds game-owned Blob decodes, dropping stale jobs without revoking game URLs', async () => {
  const vfs = new CaseInsensitiveVfsImpl(new RpgmAssetDecryptorImpl(), new MemoryRuntimeFs());
  vfs.prefetchPaused = true;
  const pending: Array<() => void> = [];
  const decode = vi.fn(() => new Promise(resolve => pending.push(() => resolve({width:8,height:6}))));
  vi.stubGlobal('Image',class { static nxrpgBlob() { return decode; } });
  const revoke = vi.spyOn(URL, 'revokeObjectURL');
  try {
    new DomShimControllerImpl(vfs).install(makeManifest());
    const a = new Image(), b = new Image(), c = new Image();
    a.src='blob:first'; b.src='blob:cancel'; c.src='blob:last'; b.src='';
    await vi.waitFor(() => expect(decode).toHaveBeenCalledOnce());
    pending[0](); await vi.waitFor(() => expect(pending.length).toBe(2));
    pending[1](); await vi.waitFor(() => expect(c.complete).toBe(true));
    expect([a.width,b.width,c.width,vfs.blobImages]).toEqual([8,0,8,2]);
    expect(revoke).not.toHaveBeenCalled();
  } finally { revoke.mockRestore(); vi.unstubAllGlobals(); }
});
