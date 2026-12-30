import { installMvSaveCodec, installMvChildren, installMvSelection, installMvUpdates } from './perf/mv-updates';
import { installResources } from './resources';
import { installTilesetBarrier } from './tilesets';
import { RpgmAssetDecryptorImpl } from './crypto/rpgm-decryptor';
import { DomShimControllerImpl } from './dom';
import { getDefaultRuntimeFs, type RuntimeFs } from './fs-adapter';
import { SwitchInputBridgeImpl } from './input';
import { NwjsSandboxShimImpl } from './nwjs';
import { PerformanceControllerImpl } from './perf';
import { IsolatedSaveStorageImpl } from './storage';
import type { LaunchManifest } from './types';
import { CaseInsensitiveVfsImpl } from './vfs';

export const DEFAULT_MANIFEST_PATH = 'sdmc:/switch/nx.rpg/runtime/launch.json';

/** Append-only run log shared with the Launcher Diagnostics tab. */
function appendRunLog(fs: RuntimeFs, logPath: string, line: string): void {
  try {
    const stamp = new Date().toISOString();
    const parent = logPath.replace(/\\/g, '/').replace(/\/+$/, '').replace(/\/[^/]*$/, '');
    if (parent && !parent.endsWith(':')) fs.mkdirSync(parent, 0o777);
    // Keep the standardized fatal prefix at column zero for older launchers.
    const record = line.startsWith('[nx.rpg][FATAL]') ? line : `[${stamp}] ${line}`;
    const bytes = new TextEncoder().encode(`${record}\n`);
    if (fs.appendFileSync) return fs.appendFileSync(logPath, bytes);
    const prev = fs.readFileSync(logPath);
    const merged = new Uint8Array((prev?.byteLength ?? 0) + bytes.byteLength);
    if (prev) merged.set(prev instanceof Uint8Array ? prev : new Uint8Array(prev), 0);
    merged.set(bytes, prev?.byteLength ?? 0);
    fs.writeFileSync(logPath, merged);
  } catch {
    // Logging must never break game launch/exit
  }
}

export interface MvzBootstrap {
  boot(manifestPath?: string): Promise<void>;
  shutdownAndReturn(fatalError?: unknown): Promise<never>;
}

export class MvzBootstrapImpl implements MvzBootstrap {
  private readonly fs: RuntimeFs;
  private manifest: LaunchManifest | null = null;
  private readonly perf = new PerformanceControllerImpl();
  private readonly storage: IsolatedSaveStorageImpl;
  private readonly input = new SwitchInputBridgeImpl();
  private readonly decryptor = new RpgmAssetDecryptorImpl();
  private readonly vfs: CaseInsensitiveVfsImpl;
  private readonly nwjs: NwjsSandboxShimImpl;
  private readonly dom: DomShimControllerImpl;

  constructor(fs?: RuntimeFs) {
    this.fs = fs ?? getDefaultRuntimeFs();
    this.storage = new IsolatedSaveStorageImpl(this.fs);
    this.vfs = new CaseInsensitiveVfsImpl(this.decryptor, this.fs);
    this.nwjs = new NwjsSandboxShimImpl(this.fs, this.vfs);
    this.dom = new DomShimControllerImpl(
      this.vfs,
      (init, maxLen, mode) => this.input.openSoftwareKeyboard(init, maxLen, mode),
      (line) => {
        if (this.manifest?.logPath) appendRunLog(this.fs, this.manifest.logPath, line);
      },
    );
  }

  async boot(manifestPath: string = DEFAULT_MANIFEST_PATH): Promise<void> {
    this.input.blockNativePlusExit();
    const raw = this.fs.readFileSync(manifestPath);
    if (!raw) {
      throw new Error(`Launch manifest not found at ${manifestPath}`);
    }
    const bytes = raw instanceof Uint8Array ? raw : new Uint8Array(raw);
    const manifest = JSON.parse(new TextDecoder().decode(bytes)) as LaunchManifest;
    // Optional sidecar keeps keyboard overrides independent of settings
    // rewritten by older launchers. No game names or event IDs in the core.
    if (/^[a-zA-Z0-9_-]{1,128}$/.test(manifest.game.id)) {
      const path = `sdmc:/switch/nx.rpg/config/games/${manifest.game.id}.keys.json`;
      try {
        const size = this.fs.statSync(path)?.size;
        if (size && size <= 4096) {
          const file = this.fs.readFileSync(path);
          if (file) {
            const data = JSON.parse(new TextDecoder().decode(file));
            if (data?.schemaVersion === 1 && typeof data.input?.analogDash === 'boolean') {
              manifest.input.analogDash = data.input.analogDash;
            }
            if (data?.schemaVersion === 1 && data.input?.keyboard && typeof data.input.keyboard === 'object') {
              manifest.input.keyboard = { ...manifest.input.keyboard, ...data.input.keyboard };
            }
          }
        }
      } catch { /* An invalid optional profile must not block boot. */ }
    }
    this.manifest = manifest;

    // 0. Session banner in the shared run log (Diagnostics tab shows the tail)
    if (manifest.logPath) {
      appendRunLog(this.fs, manifest.logPath, `[INFO] ${manifest.game.core} session start game=${manifest.game.id} engine=${manifest.game.engine}`);
    }

    // 1. Configure the native HUD and clocks before loading game scripts.
    const sw = (globalThis as any).Switch;
    sw?.setShowFps?.(manifest.video.showFps);
    this.perf.applyCpuProfile(manifest.runtime.cpuProfile);
    this.perf.installMemoryPressureGuard(manifest.coreOptions?.mvz?.maxTextureSize ?? 4096, (line) => {
      if (manifest.logPath) appendRunLog(this.fs, manifest.logPath, line);
    });
    this.vfs.onRead = (ms, background) => this.perf.recordRead(ms, background);
    if (manifest.game.engine === 'rmmv') this.dom.onMvCoreReady = () => {
      if (g.__nxJscRuntime === true) {
        installMvSaveCodec(g);
        installMvChildren(g);
        this.perf.mv.installRender(g, true);
      }
      this.perf.mv.installBlit(g);
    };
    if (manifest.game.engine === 'rmmv' && (globalThis as any).__nxJscRuntime === true) {
      this.dom.onMvWindowsReady = () => installMvSelection(g);
    }
    this.dom.onFontsChanged = () => this.perf.invalidateWidths();
    this.dom.onImageReady = (ms, shared, image) => {
      this.perf.recordImage(ms, shared);
      this.perf.bitmaps.ready(image, shared);
    };
    this.dom.onUpload = (duration, direct, status, bytes) => this.perf.recordUpload(duration, direct, status, bytes);
    let sawTitle = false, sawMap = false;
    if (manifest.logPath) this.input.onDiagnostic = line => appendRunLog(this.fs, manifest.logPath!, line);
    this.input.onFrame = (time) => {
      this.perf.recordFrame(time);
      if (!manifest.logPath || sawMap) return;
      const mz = manifest.game.engine === 'rmmz';
      const manager = g.SceneManager;
      if (!manager?._scene) return;
      // MZ stores the started flag on Scene_Base, MV on SceneManager.
      if (!(mz ? manager._scene._started : manager._sceneStarted)) return;
      const scene = manager._scene.constructor;
      if (!sawTitle && scene && scene === g.Scene_Title) {
        sawTitle = true;
        appendRunLog(this.fs, manifest.logPath, `[INFO] ${mz ? 'MZ' : 'MV'} started Scene_Title`);
      } else if (scene && scene === g.Scene_Map) {
        sawMap = true;
        appendRunLog(this.fs, manifest.logPath, `[INFO] ${mz ? 'MZ' : 'MV'} started Scene_Map`);
      }
    };

    // 2. Build case-insensitive VFS index over contentRoot
    const indexStart = performance.now();
    await this.vfs.buildIndex(manifest.game.contentRoot, manifest.game.gamePath, true);
    const indexMs = Math.round(performance.now() - indexStart);
    if (manifest.logPath) {
      appendRunLog(this.fs, manifest.logPath, `[INFO] cpuProfile=${manifest.runtime.cpuProfile} vfs index built files=${this.vfs.size()} statFallbacks=${this.vfs.statFallbacks} indexMs=${indexMs} lazyDirs=${this.vfs.pendingDirectories}`);
    }

    // 3. Configure asset decryptor from data/System.json before installing XHR/fetch hooks
    const sysAsset = this.vfs.readAssetBytes('data/System.json');
    if (sysAsset) {
      try {
        const sysJson = JSON.parse(new TextDecoder().decode(sysAsset.bytes)) as {
          encryptionKey?: string;
        };
        this.decryptor.configureFromSystemJson(sysJson.encryptionKey);
      } catch {
        // ignore invalid System.json during key probe
      }
    }

    // 4. Install isolated storage, NW.js sandbox, VFS network hooks, DOM/WebGL2 bridge, and input
    await this.storage.install(manifest);
    this.nwjs.onQuit = () => { void this.shutdownAndReturn(); };
    this.nwjs.install(manifest);
    if (typeof sw?.addGameFontFallback === 'function') {
      const mz = manifest.game.engine === 'rmmz';
      sw.addGameFontFallback('', new ArrayBuffer(0), mz);
      // Limit extra allocations; the primary CSS/FontFace path remains independent.
      let budget = 24 * 1024 * 1024;
      let count = 0;
      const paths = this.vfs.fontPaths().slice(0, 7);
      if (manifest.assets.fallbackFontPath) paths.push(manifest.assets.fallbackFontPath);
      for (const path of new Set(paths)) {
        if (count >= 8) break;
        try {
          const size = this.fs.statSync(path)?.size ?? 0;
          if (size <= 0 || size > budget) continue;
          const bytes = this.fs.readFileSync(path);
          if (!bytes || bytes.byteLength !== size) continue;
          const data = bytes instanceof ArrayBuffer ? bytes : bytes.slice().buffer as ArrayBuffer;
          sw.addGameFontFallback(path.split('/').pop(), data, mz);
          budget -= size;
          count++;
        } catch { /* Optional font unavailable: keep the system fallbacks. */ }
      }
    }
    this.vfs.onSlowRead = line => {
      if (manifest.logPath) appendRunLog(this.fs, manifest.logPath, `[IO] ${line}`);
    };
    this.vfs.prefetchDatabase();
    this.vfs.installNetworkInterceptors();
    this.dom.install(manifest);
    this.input.forms = this.dom.forms;
    const g = globalThis as any;
    if (typeof g.close !== 'function') {
      g.close = () => {
        void this.shutdownAndReturn();
      };
    }

    // 5. Evaluate RPG Maker MV / MZ index.html scripts
    if (manifest.logPath) {
      appendRunLog(this.fs, manifest.logPath, '[INFO] evaluating game scripts (index.html)');
    }
    await this.dom.evaluateIndexHtmlScripts('index.html', () => {
      if (manifest.game.engine === 'rmmv') installTilesetBarrier(g);
      if (manifest.game.engine === 'rmmv') {
        if (g.__nxJscRuntime === true) installMvUpdates(g);
        this.perf.mv.install(g);
      }
      this.perf.resources = installResources(g, manifest.game.engine === 'rmmv');
      if (manifest.game.engine === 'rmmv') {
        this.perf.skins.install(g);
        this.perf.bitmaps.onReady = b => this.perf.queue.offer(b);
        this.perf.bitmaps.onClear = () => this.perf.queue.clear();
        this.perf.bitmaps.install(g);
      }
      this.perf.observePictures(g, this.vfs);
      this.perf.observeScene(g.SceneManager);
      this.input.install(manifest, () => {
        void this.shutdownAndReturn();
      });
    });
  }

  async shutdownAndReturn(fatalError?: unknown): Promise<never> {
    try {
      this.storage.flushSync();
      this.input.dispose();
      this.perf.restoreStockClocks();

      if (this.manifest?.logPath) {
        const error = fatalError ?? this.dom.lastSceneError;
        if (error != null) {
          const msg = error instanceof Error ? error.message : String(error);
          appendRunLog(this.fs, this.manifest.logPath, `[nx.rpg][FATAL][core=${this.manifest.game.core}][game=${this.manifest.game.id}][code=JS_ERR] ${msg}`);
        } else {
          appendRunLog(this.fs, this.manifest.logPath, `[INFO] clean exit game=${this.manifest.game.id}`);
        }
      }
    } finally {
      const sw = (globalThis as any).Switch;
      if (sw && this.manifest?.returnTo && typeof sw.setNextLoad === 'function') {
        try {
          sw.setNextLoad(this.manifest.returnTo, `${this.manifest.returnTo} --from-core`);
        } catch {
          // ignore if envHasNextLoad() is false
        }
      }
      if (sw && typeof sw.exit === 'function') {
        sw.exit();
      }
    }
    throw fatalError ?? new Error('nxjs-mvz exited');
  }
}

// Auto-boot when running inside nx.js (`Switch` global present and not under Node test runner)
if (typeof (globalThis as any).Switch !== 'undefined' && typeof process === 'undefined') {
  const bootstrap = new MvzBootstrapImpl();
  bootstrap.boot().catch((err) => bootstrap.shutdownAndReturn(err));
}
