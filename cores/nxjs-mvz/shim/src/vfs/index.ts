import {
  encryptedCandidatesForPlainPath,
  mimeTypeForAssetPath,
  type RpgmAssetDecryptor,
} from '../crypto/rpgm-decryptor';
import {
  getDefaultRuntimeFs,
  isDirectoryMode,
  joinPosix,
  type RuntimeFs,
} from '../fs-adapter';

/**
 * Case-insensitive SD card Virtual File System & XHR/fetch router.
 *
 * RPG Maker MV/MZ games developed on NTFS (case-insensitive) frequently
 * request `img/Pictures/Hero.png` when the actual file on SD is `img/pictures/hero.PNG`.
 * Scans `contentRoot` once at startup into a lowercase -> real-path Map.
 */
export interface CaseInsensitiveVfs {
  buildIndex(contentRoot: string): Promise<void>;
  resolveAssetPath(relativeOrUrlPath: string): string | null;
  installNetworkInterceptors(): void;
}

export class CaseInsensitiveVfsImpl implements CaseInsensitiveVfs {
  private contentRoot = '';
  // One relative spelling per normalized key. Only real collisions need a set.
  private index = new Map<string, string | Set<string>>();
  private fileCount = 0;
  directImages = 0;
  directImageBytes = 0;
  private readonly fs: RuntimeFs;
  private readonly decryptor: RpgmAssetDecryptor;

  constructor(decryptor: RpgmAssetDecryptor, fs?: RuntimeFs) {
    this.decryptor = decryptor;
    this.fs = fs ?? getDefaultRuntimeFs();
  }

  async buildIndex(contentRoot: string): Promise<void> {
    this.contentRoot = contentRoot.replace(/\\/g, '/').replace(/\/+$/, '');
    this.clearPrefetch();
    this.index.clear();
    this.fileCount = 0;
    this.statFallbacks = 0;
    this.walk(this.contentRoot, '');
  }

  statFallbacks = 0;

  private walk(absDir: string, relPrefix: string): void {
    const entries = this.fs.readDirEntriesSync?.(absDir) ?? this.fs.readDirSync(absDir);
    if (!entries) return;
    for (const entry of entries) {
      const name = typeof entry === 'string' ? entry : entry.name;
      if (!name || name === '.' || name === '..') continue;
      const absChild = joinPosix(absDir, name);
      const relChild = relPrefix ? `${relPrefix}/${name}` : name;
      // Old runtimes return bare names. Some devices also return DT_UNKNOWN.
      let directory: boolean;
      if (typeof entry === 'string' || (!entry.isFile && !entry.isDirectory)) {
        this.statFallbacks++;
        const st = this.fs.statSync(absChild);
        directory = !!st && isDirectoryMode(st.mode);
      } else {
        directory = entry.isDirectory;
      }
      if (directory) {
        this.walk(absChild, relChild);
      } else {
        const alias = relChild.normalize('NFC').toLowerCase();
        const previous = this.index.get(alias);
        if (previous === undefined) this.index.set(alias, relChild);
        else if (typeof previous === 'string') {
          if (previous === relChild) continue;
          this.index.set(alias, new Set([previous, relChild]));
        } else {
          if (previous.has(relChild)) continue;
          previous.add(relChild);
        }
        this.fileCount++;
      }
    }
  }

  fontPaths(): string[] {
    const paths: string[] = [];
    for (const [key, value] of this.index) {
      if (!/^fonts\/[^/]+\.(ttf|ttc|otf)$/.test(key)) continue;
      if (typeof value === 'string') paths.push(value);
      else for (const path of value) paths.push(path);
    }
    return paths.sort((a, b) => {
      const left = a.toLowerCase(), right = b.toLowerCase();
      return left < right ? -1 : left > right ? 1 : a < b ? -1 : a > b ? 1 : 0;
    }).map(path => joinPosix(this.contentRoot, path));
  }

  size(): number {
    return this.fileCount;
  }

  normalizeRelativePath(relativeOrUrlPath: string): string {
    return this.relativePath(relativeOrUrlPath).normalize('NFC').toLowerCase();
  }

  private relativePath(relativeOrUrlPath: string): string {
    let raw = relativeOrUrlPath;
    const qIdx = raw.indexOf('?');
    if (qIdx >= 0) raw = raw.slice(0, qIdx);
    const hIdx = raw.indexOf('#');
    if (hIdx >= 0) raw = raw.slice(0, hIdx);

    if (raw.startsWith('http://') || raw.startsWith('https://')) {
      try {
        const u = new URL(raw);
        raw = u.pathname;
      } catch {
        // ignore
      }
    } else if (raw.startsWith('file://')) {
      raw = raw.slice('file://'.length);
    }

    try {
      if (raw.includes('%')) {
        raw = decodeURIComponent(raw);
      }
    } catch {
      // Keep original string if malformed percent-encoding
    }

    raw = raw.replace(/\\/g, '/');

    if (this.contentRoot && raw.toLowerCase().startsWith(this.contentRoot.toLowerCase() + '/')) {
      raw = raw.slice(this.contentRoot.length + 1);
    }

    while (raw.startsWith('./')) raw = raw.slice(2);
    while (raw.startsWith('/')) raw = raw.slice(1);

    // Collapse redundant segments and reject `..` directory traversal
    const segments: string[] = [];
    for (const seg of raw.split('/')) {
      if (!seg || seg === '.') continue;
      if (seg === '..') {
        if (segments.length > 0) segments.pop();
        continue;
      }
      segments.push(seg);
    }
    return segments.join('/');
  }

  resolveAssetPath(relativeOrUrlPath: string): string | null {
    const relative = this.relativePath(relativeOrUrlPath);
    const relLower = relative.normalize('NFC').toLowerCase();
    if (!relLower) return null;

    const direct = this.index.get(relLower);
    if (typeof direct === 'string') return joinPosix(this.contentRoot, direct);
    if (direct?.has(relative)) return joinPosix(this.contentRoot, relative);

    // Fallback to encrypted MV/MZ variants if plain `.png`/`.ogg`/`.m4a` was requested
    for (const encCandidate of encryptedCandidatesForPlainPath(relLower)) {
      const hit = this.index.get(encCandidate);
      if (typeof hit === 'string') return joinPosix(this.contentRoot, hit);
    }

    return null;
  }

  onRead?: (ms: number, async: boolean) => void;
  private warm?: { path: string; read: Promise<ArrayBuffer | Uint8Array | null>; expires: number };
  prefetches = 0;
  prefetchHits = 0;
  prefetchPaused = false;
  clearPrefetch() { this.warm = undefined; }

  // One short-lived read, not a decoded-image cache. Retain raw bytes so
  // the eventual requester still chooses the correct encrypted/plain path.
  prefetch(path: string) {
    if (this.prefetchPaused || this.warm || this.activeReads || !this.fs.readFile) return;
    const actual = this.resolveAssetPath(path);
    if (!actual) return;
    const size = this.fs.statSync(actual)?.size;
    if (!size || size > 4 * 1024 * 1024) return;
    const start = performance.now();
    this.prefetches++;
    const read = this.readRaw(actual).catch(() => null);
    this.warm = { path: actual, read, expires: start + 5000 };
    setTimeout(() => { if (this.warm?.expires === start + 5000) this.clearPrefetch(); }, 5000);
  }
  private activeReads = 0;
  private readonly waiting: Array<() => void> = [];

  get hasAsyncReads(): boolean { return typeof this.fs.readFile === 'function'; }

  // Limit outstanding SD operations so image/audio decoders can also use libuv.
  async readAssetAsync(path: string, cancelled?: () => boolean) {
    if (!this.fs.readFile) return this.readAssetBytes(path);
    const actual = this.resolveAssetPath(path);
    if (!actual || cancelled?.()) return null;
    if (this.warm?.path === actual) {
      const entry = this.warm;
      this.clearPrefetch();
      const raw = await entry.read;
      if (cancelled?.()) return null;
      if (raw) {
        this.prefetchHits++;
        return this.prepareAsset(path, actual, raw);
      }
    }
    const raw = await this.readRaw(actual, cancelled);
    return cancelled?.() ? null : this.prepareAsset(path, actual, raw);
  }

  private async readRaw(actual: string, cancelled?: () => boolean) {
    if (this.activeReads >= 2) await new Promise<void>(resolve => this.waiting.push(resolve));
    else this.activeReads++;
    try {
      if (cancelled?.()) return null;
      const start = performance.now();
      const raw = await this.fs.readFile!(actual);
      this.onRead?.(performance.now() - start, true);
      return raw;
    } finally {
      const next = this.waiting.shift();
      if (next) next();
      else this.activeReads--;
    }
  }

  readAssetBytes(relativeOrUrlPath: string) {
    const actualPath = this.resolveAssetPath(relativeOrUrlPath);
    if (!actualPath) return null;
    const start = performance.now();
    const raw = this.fs.readFileSync(actualPath);
    this.onRead?.(performance.now() - start, false);
    return this.prepareAsset(relativeOrUrlPath, actualPath, raw);
  }

  private prepareAsset(relativeOrUrlPath: string, actualPath: string, raw: ArrayBuffer | Uint8Array | null) {
    if (!raw) return null;
    let bytes: Uint8Array = raw instanceof Uint8Array ? raw : new Uint8Array(raw);
    // Only pre-decrypt when a caller asked for a plain asset path (.png/.ogg/.m4a)
    // and VFS fell back to an encrypted file (.rpgmvp/.rpgmvo/.png_/...).
    // When RPG Maker MV/MZ's own Decrypter explicitly requests an encrypted path,
    // keep the RPGMV header intact so Decrypter.decryptArrayBuffer() does not fail.
    if (
      this.decryptor.isEncryptedPath(actualPath) &&
      !this.decryptor.isEncryptedPath(relativeOrUrlPath)
    ) {
      bytes = this.decryptor.decryptBuffer(bytes);
    }
    return {
      bytes,
      // nx.js returns a fresh ArrayBuffer per read. Injected adapters may
      // return shared views, which must never be handed out for mutation.
      owned: raw instanceof ArrayBuffer && this.fs.freshReadBuffers === true && bytes.buffer === raw,
      mime: mimeTypeForAssetPath(actualPath),
      actualPath,
    };
  }

  installNetworkInterceptors(): void {
    const vfs = this;
    const g = globalThis as any;
    const origFetch = typeof g.fetch === 'function' ? g.fetch.bind(g) : null;

    g.fetch = async (input: RequestInfo | URL, init?: RequestInit): Promise<Response> => {
      const urlStr = typeof input === 'string' ? input : input instanceof URL ? input.href : input.url;
      const isPassThroughScheme =
        urlStr.startsWith('http://') ||
        urlStr.startsWith('https://') ||
        urlStr.startsWith('blob:') ||
        urlStr.startsWith('data:') ||
        urlStr.startsWith('romfs:');
      if (!isPassThroughScheme) {
        const asset = await vfs.readAssetAsync(urlStr);
        if (asset) {
          return new Response(asset.bytes as any, {
            status: 200,
            headers: { 'content-type': asset.mime },
          });
        }
        return new Response(null, { status: 404, statusText: 'Not Found' });
      }
      if (origFetch) return origFetch(input, init);
      return new Response(null, { status: 404 });
    };

    // Provide lightweight XMLHttpRequest shim for RPG Maker MV/MZ DataManager & WebAudio
    // Some MV database plugins rely on request order during Scene_Boot.
    // Keep both SD reads in flight, but dispatch boot callbacks in FIFO order.
    let bootTail = Promise.resolve();
    class NxRpgXMLHttpRequest {
      static readonly UNSENT = 0;
      static readonly OPENED = 1;
      static readonly HEADERS_RECEIVED = 2;
      static readonly LOADING = 3;
      static readonly DONE = 4;
      readonly UNSENT = 0;
      readonly OPENED = 1;
      readonly HEADERS_RECEIVED = 2;
      readonly LOADING = 3;
      readonly DONE = 4;
      responseURL = '';
      private mime = '';
      private size = 0;
      getResponseHeader(name: string): string | null {
        if (!this.mime) return null;
        switch (name.toLowerCase()) {
          case 'content-type': return this.mime;
          case 'content-length': return String(this.size);
          default: return null;
        }
      }
      getAllResponseHeaders(): string {
        return this.mime ? `content-length: ${this.size}\r\ncontent-type: ${this.mime}\r\n` : '';
      }
      status = 0;
      statusText = '';
      readyState = 0;
      responseType: '' | 'text' | 'arraybuffer' | 'json' | 'blob' = '';
      response: any = null;
      responseText = '';
      mimeOverride = '';
      onload: ((event: any) => void) | null = null;
      onerror: ((event: any) => void) | null = null;
      onabort: ((event: any) => void) | null = null;
      onloadend: ((event: any) => void) | null = null;
      onreadystatechange: ((event: any) => void) | null = null;
      private asynchronous = true;
      private generation = 0;
      private sending = false;
      private url = '';
      private listeners = new Map<string, Array<(ev?: any) => void>>();

      addEventListener(type: string, fn: (ev?: any) => void): void {
        const list = this.listeners.get(type) ?? [];
        list.push(fn);
        this.listeners.set(type, list);
      }
      removeEventListener(type: string, fn: (ev?: any) => void): void {
        const list = this.listeners.get(type);
        if (!list) return;
        this.listeners.set(
          type,
          list.filter((f) => f !== fn),
        );
      }
      private emit(type: string): void {
        const event = { type, target: this, currentTarget: this, lengthComputable: !!this.mime, loaded: this.size, total: this.size };
        const handler = (this as any)[`on${type}`];
        handler?.call(this, event);
        for (const fn of [...(this.listeners.get(type) ?? [])]) fn.call(this, event);
      }
      overrideMimeType(mime: string): void {
        this.mimeOverride = mime;
      }
      setRequestHeader(): void {}
      private reset(): void {
        this.generation++;
        this.sending = false;
        this.responseURL = this.mime = '';
        this.size = this.status = 0;
        this.statusText = this.responseText = this.mimeOverride = '';
        this.response = null;
      }
      open(_method: string, url: string, async = true): void {
        this.reset();
        this.asynchronous = async;
        this.url = String(url);
        this.readyState = 1;
        this.emit('readystatechange');
      }
      abort(): void {
        const wasSending = this.sending;
        this.reset();
        this.readyState = 0;
        if (wasSending) {
          this.emit('abort');
          this.emit('loadend');
        }
      }
      send(): void {
        if (this.readyState !== 1 || this.sending) throw new Error('InvalidStateError');
        this.sending = true;
        const request = this.generation;
        const complete = (type: string) => {
          this.sending = false;
          this.readyState = 4;
          this.emit('readystatechange');
          if (request === this.generation) this.emit(type);
          if (request === this.generation) this.emit('loadend');
        };
        const receive = (asset: ReturnType<typeof vfs.readAssetBytes>) => {
          if (request !== this.generation) return;
          if (!asset) {
            this.status = 404;
            this.statusText = 'Not Found';
            complete('error');
            return;
          }
          this.status = 200;
          this.statusText = 'OK';
          this.responseURL = this.url;
          this.mime = asset.mime || 'application/octet-stream';
          this.size = asset.bytes.byteLength;
          if (this.asynchronous) {
            this.readyState = 2;
            this.emit('readystatechange');
            if (request !== this.generation) return;
            this.readyState = 3;
            this.emit('readystatechange');
            if (request !== this.generation) return;
            this.emit('progress');
            if (request !== this.generation) return;
          }
          if (this.responseType === 'blob') {
            this.response = new Blob([asset.bytes as any], { type: this.mimeOverride || asset.mime });
          } else if (this.responseType === 'arraybuffer') {
            const { bytes, owned } = asset;
            this.response = owned && !bytes.byteOffset && bytes.byteLength === bytes.buffer.byteLength
              ? bytes.buffer : bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength);
          } else {
            const text = new TextDecoder().decode(asset.bytes);
            this.responseText = text;
            if (this.responseType === 'json') {
              try {
                this.response = JSON.parse(text);
              } catch {
                this.response = null;
              }
            } else {
              this.response = text;
            }
          }
          complete('load');
        };
        if (this.asynchronous) this.emit('loadstart');
        if (request !== this.generation) return;
        if (!this.asynchronous) {
          receive(vfs.readAssetBytes(this.url));
        } else if (vfs.hasAsyncReads) {
          const stale = () => request !== this.generation;
          const read = vfs.readAssetAsync(this.url, stale);
          const failed = () => {
            if (stale()) return;
            this.status = 0;
            this.statusText = 'Read failed';
            complete('error');
          };
          if (typeof g.Scene_Boot === 'function' && g.SceneManager?._scene instanceof g.Scene_Boot) {
            const previous = bootTail;
            // Attach rejection handling immediately, even when waiting for another read.
            const ready = read.then(asset => () => receive(asset), () => failed);
            bootTail = previous.then(() => ready).then(deliver => {
              try { deliver(); }
              catch (error) { queueMicrotask(() => { throw error; }); }
            });
          } else {
            void read.then(receive, failed);
          }
        } else {
          queueMicrotask(() => {
            if (request === this.generation) receive(vfs.readAssetBytes(this.url));
          });
        }
      }
    }

    g.XMLHttpRequest = NxRpgXMLHttpRequest;
  }
}
