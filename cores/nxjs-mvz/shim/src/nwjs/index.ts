import type { CaseInsensitiveVfsImpl } from '../vfs';
import {
  dirnamePosix,
  getDefaultRuntimeFs,
  isDirectoryMode,
  joinPosix,
  recoverSaveSync,
  SAVE_TRANSACTION_DIR,
  writeFileAtomicSync,
  type RuntimeFs,
} from '../fs-adapter';
import type { LaunchManifest } from '../types';

/**
 * Sandboxed NW.js (`nw`, `require('fs')`, `require('path')`, `process`) compatibility shim.
 *
 * Why needed:
 * - When `Utils.isNwjs()` returns `true`, RPG Maker MV/MZ `StorageManager` writes
 *   `.rpgsave` / `.rmmzsave` files via `require('fs')` instead of `localStorage`,
 *   and many YEP / VisuStella plugins inspect `process.mainModule.filename` or `nw.Window.get()`.
 * - All write operations targeting `<contentRoot>/save/` are transparently redirected
 *   to `manifest.game.savePath` using atomic temp-file writes.
 */
export interface NwjsSandboxShim {
  install(manifest: LaunchManifest): void;
}

function normalizePosix(p: string): string {
  const s = p.replace(/\\/g, '/');
  const hasPrefix = s.match(/^([a-zA-Z0-9_-]+:\/)/)?.[1] ?? (s.startsWith('/') ? '/' : '');
  const rest = hasPrefix ? s.slice(hasPrefix.length) : s;
  const parts: string[] = [];
  for (const seg of rest.split('/')) {
    if (!seg || seg === '.') continue;
    if (seg === '..') {
      if (parts.length > 0) parts.pop();
      continue;
    }
    parts.push(seg);
  }
  return hasPrefix + parts.join('/');
}

export class NwjsSandboxShimImpl implements NwjsSandboxShim {
  private readonly fs: RuntimeFs;
  onQuit?: () => void;
  private contentRoot = '';
  private saveRoot = '';

  constructor(fs?: RuntimeFs, private readonly vfs?: CaseInsensitiveVfsImpl) {
    this.fs = fs ?? getDefaultRuntimeFs();
  }

  /**
   * Maps any save-related path (relative `save/...` or `<contentRoot>/save/...`)
   * into `<savePath>/save/...`, returning both the primary isolated write path
   * and an optional Copy-on-Write read fallback inside `<contentRoot>`.
   */
  resolvePath(rawPath: string): { writePath: string; readFallback: string | null } {
    const clean = normalizePosix(rawPath);
    const contentLower = this.contentRoot.toLowerCase();
    const saveLower = this.saveRoot.toLowerCase();

    if (clean.toLowerCase().startsWith(saveLower + '/') || clean.toLowerCase() === saveLower) {
      this.checkSavePath(clean);
      return { writePath: clean, readFallback: null };
    }

    let rel = clean;
    if (clean.toLowerCase().startsWith(contentLower + '/')) {
      rel = clean.slice(this.contentRoot.length + 1);
    } else if (clean.toLowerCase() === contentLower) {
      rel = '';
    }

    const original = joinPosix(this.contentRoot, rel);
    const physical = this.vfs?.physicalPath(original) ?? original;
    const relLower = rel.toLowerCase();
    if (relLower === 'save' || relLower.startsWith('save/')) {
      this.checkSavePath(rel);
      return {
        writePath: joinPosix(this.saveRoot, rel),
        readFallback: physical,
      };
    }

    // Non-save path inside contentRoot: read-only from contentRoot
    return {
      writePath: physical,
      readFallback: null,
    };
  }

  private checkSavePath(path: string): void {
    if (path.toLowerCase().split('/').includes(SAVE_TRANSACTION_DIR)) {
      throw new Error('EACCES: reserved save transaction directory');
    }
  }

  private isInsideSaveRoot(absPath: string): boolean {
    const norm = absPath.toLowerCase();
    const save = this.saveRoot.toLowerCase();
    return norm === save || norm.startsWith(save + '/');
  }

  private recoverSave(path: string): void {
    if (this.isInsideSaveRoot(path) && path.toLowerCase() !== this.saveRoot.toLowerCase()) {
      recoverSaveSync(this.fs, path);
    }
  }

  install(manifest: LaunchManifest): void {
    this.contentRoot = manifest.game.contentRoot.replace(/\\/g, '/').replace(/\/+$/, '');
    this.saveRoot = manifest.game.savePath.replace(/\\/g, '/').replace(/\/+$/, '');

    if (manifest.coreOptions?.mvz?.pretendNwjs === false) {
      return;
    }

    const self = this;
    const pathModule = {
      sep: '/',
      delimiter: ':',
      isAbsolute: (p: string) => /^(?:[\w-]+:)?[\\/]/.test(p),
      normalize: (p: string) => normalizePosix(p) || '.',
      join: (...args: string[]) => {
        const joined = args.filter(Boolean).join('/');
        const normalized = normalizePosix(joined) || '.';
        // MV and MZ concatenate the save filename to path.join(base, 'save/').
        return /[\\/]$/.test(joined) && !normalized.endsWith('/') ? `${normalized}/` : normalized;
      },
      resolve: (...args: string[]) => normalizePosix(joinPosix(self.contentRoot, ...args)),
      dirname: (p: string) => dirnamePosix(p),
      basename: (p: string, ext?: string) => {
        const clean = p.replace(/\\/g, '/').replace(/\/+$/, '');
        const idx = clean.lastIndexOf('/');
        const base = idx >= 0 ? clean.slice(idx + 1) : clean;
        return ext && base.endsWith(ext) ? base.slice(0, -ext.length) : base;
      },
      extname: (p: string) => {
        const clean = p.replace(/\\/g, '/');
        const base = clean.replace(/\/+$/, '').split('/').pop() ?? '';
        const idx = base.lastIndexOf('.');
        return idx > 0 && base !== '..' ? base.slice(idx) : '';
      },
    };

    const fsModule = {
      existsSync(target: string): boolean {
        const { writePath, readFallback } = self.resolvePath(target);
        self.recoverSave(writePath);
        if (self.fs.statSync(writePath) !== null) return true;
        if (readFallback && self.fs.statSync(readFallback) !== null) return true;
        return false;
      },
      mkdirSync(target: string): void {
        const { writePath } = self.resolvePath(target);
        if (!self.isInsideSaveRoot(writePath)) return;
        self.fs.mkdirSync(writePath, 0o777);
      },
      readFileSync(target: string, opts?: string | { encoding?: string }): string | Uint8Array {
        const { writePath, readFallback } = self.resolvePath(target);
        self.recoverSave(writePath);
        let raw = self.fs.readFileSync(writePath);
        if (!raw && readFallback) {
          raw = self.fs.readFileSync(readFallback);
        }
        if (!raw) {
          throw new Error(`ENOENT: no such file '${target}'`);
        }
        const bytes = raw instanceof Uint8Array ? raw : new Uint8Array(raw);
        const enc = typeof opts === 'string' ? opts : opts?.encoding;
        const codec = enc?.toLowerCase().replace('-', '');
        if (codec === 'utf16le' || codec === 'ucs2') {
          let result = '';
          for (let i = 0; i + 1 < bytes.length; i += 2) result += String.fromCharCode(bytes[i] | bytes[i + 1] << 8);
          return result;
        }
        if (codec === 'utf8') {
          return new TextDecoder().decode(bytes);
        }
        return bytes;
      },
      writeFileSync(target: string, data: string | Uint8Array): void {
        const { writePath } = self.resolvePath(target);
        if (!self.isInsideSaveRoot(writePath)) {
          throw new Error(`EROFS: write blocked outside isolated save directory '${target}'`);
        }
        writeFileAtomicSync(self.fs, writePath, data);
      },
      appendFileSync(target: string, data: string | Uint8Array): void {
        if (!self.isInsideSaveRoot(self.resolvePath(target).writePath)) throw new Error('EROFS: append outside save directory');
        const prior = fsModule.existsSync(target) ? fsModule.readFileSync(target) as Uint8Array : new Uint8Array();
        const more = typeof data === 'string' ? new TextEncoder().encode(data) : data;
        const result = new Uint8Array(prior.length + more.length);
        result.set(prior);
        result.set(more, prior.length);
        fsModule.writeFileSync(target, result);
      },
      renameSync(source: string, target: string): void {
        const from = self.resolvePath(source);
        const to = self.resolvePath(target).writePath;
        if (!self.isInsideSaveRoot(from.writePath) || !self.isInsideSaveRoot(to)) {
          throw new Error(`EROFS: rename blocked outside isolated save directory '${source}' -> '${target}'`);
        }
        recoverSaveSync(self.fs, from.writePath);
        recoverSaveSync(self.fs, to);
        // MZ backs up an existing save before writing it. Legacy files stay read-only.
        if (!self.fs.statSync(from.writePath) && from.readFallback) {
          const legacy = self.fs.readFileSync(from.readFallback);
          if (legacy) {
            const bytes = legacy instanceof Uint8Array ? legacy : new Uint8Array(legacy);
            writeFileAtomicSync(self.fs, to, bytes);
            return;
          }
        }
        self.fs.renameSync(from.writePath, to);
      },
      unlinkSync(target: string): void {
        const { writePath, readFallback } = self.resolvePath(target);
        self.recoverSave(writePath);
        if (!self.isInsideSaveRoot(writePath)) return;
        if (readFallback && !self.fs.statSync(writePath) && self.fs.statSync(readFallback)) return;
        self.fs.removeSync(writePath);
      },
      readdirSync(target: string): string[] {
        const { writePath, readFallback } = self.resolvePath(target);
        const merged = new Set<string>();
        const contents = (path: string) => {
          if (self.isInsideSaveRoot(path)) {
            const txn = joinPosix(path, SAVE_TRANSACTION_DIR);
            const pending = new Set([
              ...(self.fs.readDirSync(joinPosix(txn, 'old')) ?? []),
              ...(self.fs.readDirSync(joinPosix(txn, 'new')) ?? []),
            ]);
            for (const name of pending) {
              if (name !== '.' && name !== '..') recoverSaveSync(self.fs, joinPosix(path, name));
            }
            return (self.fs.readDirSync(path) ?? []).filter(name => name.toLowerCase() !== SAVE_TRANSACTION_DIR);
          }
          const names = self.fs.readDirSync(path) ?? [];
          return self.vfs?.directoryNames(path, names) ?? names;
        };
        for (const n of contents(writePath)) merged.add(n);
        if (readFallback) {
          for (const n of contents(readFallback)) merged.add(n);
        }
        return [...merged];
      },
      statSync(target: string) {
        const { writePath, readFallback } = self.resolvePath(target);
        self.recoverSave(writePath);
        const st = self.fs.statSync(writePath) ?? (readFallback ? self.fs.statSync(readFallback) : null);
        if (!st) throw new Error(`ENOENT: '${target}'`);
        return {
          size: st.size,
          mtime: new Date(st.mtime * 1000),
          mtimeMs: st.mtime * 1000,
          isFile: () => !isDirectoryMode(st.mode),
          isDirectory: () => isDirectoryMode(st.mode),
        };
      },
    };

    // Callback and promise variants deliberately share the exact sandbox
    // checks and legacy-save fallback of their synchronous counterparts.
    const promises: Record<string, (...args: any[]) => Promise<any>> = {};
    const api: any = { ...fsModule, promises };
    for (const [key, fn] of Object.entries(fsModule)) {
      const name = key.slice(0, -4);
      if (name === 'exists') {
        api.exists = (path: string, cb: (exists: boolean) => void) => queueMicrotask(() => cb(fsModule.existsSync(path)));
        continue;
      }
      promises[name] = (...args) => Promise.resolve().then(() => Reflect.apply(fn, fsModule, args));
      api[name] = (...args: any[]) => {
        const callback = args.pop();
        if (typeof callback !== 'function') throw new TypeError('Callback required');
        queueMicrotask(() => {
          let result;
          try { result = Reflect.apply(fn, fsModule, args); }
          catch (err) { callback(err); return; }
          callback(null, result);
        });
      };
    }
    const g = globalThis as any;
    const quit = () => self.onQuit?.();
    // Effekseer uses the Node clock whenever it sees the NW.js process object.
    const startedAt = Date.now();
    const nanosecondsPerSecond = 1_000_000_000n;
    const nowNanoseconds = () => BigInt(Math.floor(
      (g.performance?.now() ?? Date.now() - startedAt) * 1_000_000,
    ));
    const hrtime = (previous?: [number, number]): [number, number] => {
      let elapsed = nowNanoseconds();
      if (previous) {
        elapsed -= BigInt(previous[0]) * nanosecondsPerSecond + BigInt(previous[1]);
      }
      const nanoseconds = (elapsed % nanosecondsPerSecond + nanosecondsPerSecond) % nanosecondsPerSecond;
      return [Number((elapsed - nanoseconds) / nanosecondsPerSecond), Number(nanoseconds)];
    };
    hrtime.bigint = nowNanoseconds;
    const events = new Map<string, Function[]>();
    const on = (name: string, fn: Function) => {
      const list = events.get(name) ?? [];
      list.push(fn);
      events.set(name, list);
      return g.process;
    };
    const off = (name: string, fn: Function) => {
      const list = events.get(name);
      const i = list?.lastIndexOf(fn) ?? -1;
      if (i >= 0) list!.splice(i, 1);
      return g.process;
    };
    g.process = {
      version: 'v20.0.0',
      execPath: joinPosix(this.contentRoot, 'Game.exe'),
      title: manifest.game.title,
      exit: quit,
      platform: 'win32',
      versions: { node: '20.0.0', nw: '0.49.2', 'node-webkit': '0.49.2', 'nw-flavor': 'normal' },
      argv: [],
      mainModule: { filename: joinPosix(this.contentRoot, 'index.html') },
      cwd: () => this.contentRoot,
      env: {},
      hrtime,
      nextTick: (fn: (...args: any[]) => void, ...args: any[]) =>
        queueMicrotask(() => fn(...args)),
      on, addListener: on, off, removeListener: off,
      removeAllListeners: (name?: string) => {
        if (name === undefined) events.clear(); else events.delete(name);
        return g.process;
      },
      once(name: string, fn: Function) {
        const once = (...args: any[]) => { off(name, once); fn.apply(g.process, args); };
        return on(name, once);
      },
      emit(name: string, ...args: any[]) {
        const list = events.get(name)?.slice() ?? [];
        for (const fn of list) fn.apply(g.process, args);
        return list.length > 0;
      },
    };
    const makeWindowHandle = () => ({
      show: () => {},
      focus: () => {},
      close: quit,
      enterFullscreen: () => {},
      leaveFullscreen: () => {},
      // The Switch runtime has no inspector window. Closing it is idempotent.
      showDevTools: () => {},
      closeDevTools: () => {},
      isDevToolsOpen: () => false,
      setResizable: () => {},
      resizeTo: () => {},
      moveTo: () => {},
      on: () => {},
    });
    const mainWindow = makeWindowHandle();
    let clipboard = '';
    g.nw = {
      process: g.process,
      App: {
        argv: [],
        fullArgv: [],
        dataPath: this.saveRoot,
        manifest: { name: manifest.game.title },
        quit,
        on: () => {},
      },
      Window: {
        get: () => mainWindow,
        open: makeWindowHandle,
      },
      Clipboard: {
        get: () => ({
          get: () => clipboard,
          set: (text: string) => { clipboard = String(text); },
          clear: () => { clipboard = ''; },
        }),
      },
    };
    g.require = (id: string): unknown => {
      id = id.replace(/^node:/, '');
      if (id === 'fs') return api;
      if (id === 'fs/promises') return promises;
      if (id === 'process') return g.process;
      if (id === 'path') return pathModule;
      if (id === 'nw.gui') return g.nw;
      // Plugins and the engine must share constructors and texture caches.
      if (id === 'pixi.js' && g.PIXI != null) return g.PIXI;
      throw new Error(`Module '${id}' is not available in nx.rpg NW.js sandbox`);
    };
  }
}
