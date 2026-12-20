import type { CaseInsensitiveVfsImpl } from '../vfs';
import { PicturePass } from './pictures';
import type { CpuProfile } from '../types';

/** PcvModuleId.CpuBus from @nx.js/clkrst */
const PCV_MODULE_CPU_BUS = 0x40000001;

/**
 * Switch PCV CPU clock controller (via `clkrst` service) & memory pressure monitor
 * (via `Switch.memoryUsage()` + PixiJS texture cache eviction under sustained pressure).
 */
export interface PerformanceController {
  applyCpuProfile(profile: CpuProfile): void;
  restoreStockClocks(): void;
  installMemoryPressureGuard(maxTextureSize: number): void;
}

const PROFILE_HZ: Record<CpuProfile, number> = {
  system_default: 0,  // never touch clkrst: Horizon powerd / user OC kip keeps control
  stock_1020: 1020000000,
  boost_1581: 1581000000,
  boost_1785: 1785000000,
};

export class PerformanceControllerImpl implements PerformanceController {
  private sessionSrv: any = null;
  private monitorId: any = null;

  applyCpuProfile(profile: CpuProfile): void {
    const hz = PROFILE_HZ[profile] ?? 0;
    if (hz === 0) return;

    try {
      const sw = (globalThis as any).Switch;
      if (!sw || typeof sw.Service !== 'function') return;
      const clkrst = new sw.Service('clkrst');
      const sessionSrv = new sw.Service();
      const inArr = new Uint32Array([PCV_MODULE_CPU_BUS, 3]);
      clkrst.dispatchIn(0, inArr.buffer, { outObjects: [sessionSrv] });
      sessionSrv.dispatchIn(7, new Uint32Array([hz]).buffer);
      this.sessionSrv = sessionSrv;
    } catch {
      // Non-fatal if clkrst service is unavailable in emulator
    }
  }

  restoreStockClocks(): void {
    if (this.monitorId !== null) {
      clearInterval(this.monitorId);
      this.monitorId = null;
    }
    try {
      // Only reset when we actually raised the clock in this session.
      if (this.sessionSrv) {
        this.sessionSrv.dispatchIn(7, new Uint32Array([PROFILE_HZ.stock_1020]).buffer);
        this.sessionSrv.close?.();
        this.sessionSrv = null;
      }
    } catch {
      // ignore on exit
    }
  }

  readonly pictures = new PicturePass();
  private vfs?: CaseInsensitiveVfsImpl;

  observePictures(runtime: any, vfs: CaseInsensitiveVfsImpl) {
    this.vfs = vfs;
    const proto = runtime.Game_Interpreter?.prototype;
    const command = proto && Object.getOwnPropertyDescriptor(proto, 'command101');
    if (!command?.writable || typeof command.value !== 'function') return;
    // Show Text advances the interpreter to the next command and waits.
    // Only look ahead along a straight path; never execute game expressions.
    proto.command101 = function () {
      const result = command.value.apply(this, arguments);
      if (this._waitMode !== 'message' || !this._list) return result;
      try {
        for (let i = this._index; i < this._index + 8; i++) {
          const next = this._list[i];
          if (!next) break;
          if ([108, 408, 230, 401].includes(next.code)) continue;
          const pic = next.code === 231;
          const name = pic ? next.parameters[1] : next.code === 101 ? next.parameters[0] : '';
          if (typeof name === 'string' && name && !name.includes('\\') && !name.includes('..')) {
            vfs.prefetch(`img/${pic ? 'pictures' : 'faces'}/${name.split('/').map(encodeURIComponent).join('/')}.png`);
          }
          break;
        }
      } catch { /* Speculation cannot break an event or a save. */ }
      return result;
    };
  }
  private previousFrame = -1;
  private frames = 0;
  private slow = 0;
  private longest = 0;

  private elapsed = 0;
  private uploads = 0;
  private direct = 0;
  private uploadMs = 0;
  private frameUploadMs = 0;
  private worstUploadMs = 0;
  private uploadSlowFrames = 0;

  private syncReads = 0;
  private asyncReads = 0;
  private syncMs = 0;
  private asyncMaxMs = 0;
  private images = 0;
  private sharedImages = 0;
  private imageMaxMs = 0;
  private frameSync = 0;
  private ticks = 0;
  private longestTick = 0;
  private messageActive = false;
  private scene = '';
  private costs = { message: 0, draw: 0, measure: 0, events: 0, screen: 0 };
  private worstDetail = '';
  private longestDialogue = 0;
  private dialogueDetail = '';
  private frameLogic = 0;
  private frameChange = 0;
  private frameRender = 0;
  private worstSync = 0;
  private worstLogic = 0;
  private worstChange = 0;
  private worstRender = 0;

  recordRead(ms: number, background: boolean): void {
    if (background) {
      this.asyncReads++;
      this.asyncMaxMs = Math.max(this.asyncMaxMs, ms);
    } else {
      this.syncReads++;
      this.syncMs += ms;
      this.frameSync += ms;
    }
  }

  recordImage(ms: number, shared: boolean): void {
    this.images++;
    if (shared) this.sharedImages++;
    this.imageMaxMs = Math.max(this.imageMaxMs, ms);
  }

  // Observe the engine entry points after plugins finish installing. Never
  // change the timestep, skip a tick or time individual plugin callbacks.
  observeScene(manager: any, runtime: any = globalThis): void {
    if (!manager) return;
    const monitor = this;
    this.pictures.install(runtime);
    // Inclusive timings may overlap. Keep only two snapshots per log interval,
    // so an unrelated scene transition cannot obscure a dialogue stall.
    function timeMethod(proto: any, key: string, bucket: keyof typeof monitor.costs) {
      const desc = proto && Object.getOwnPropertyDescriptor(proto, key);
      if (!desc?.writable || typeof desc.value !== 'function') return;
      const original = desc.value;
      proto[key] = function (this: any) {
        if (bucket === 'message' && (this._textState || this.pause)) monitor.messageActive = true;
        const start = performance.now();
        try { return original.apply(this, arguments); }
        finally {
          monitor.costs[bucket] += performance.now() - start;
          if (bucket === 'message' && this._textState) monitor.messageActive = true;
        }
      };
    }
    timeMethod(runtime.Window_Message?.prototype, 'update', 'message');
    timeMethod(runtime.Bitmap?.prototype, 'drawText', 'draw');
    timeMethod(runtime.Bitmap?.prototype, 'measureTextWidth', 'measure');
    timeMethod(runtime.Game_Map?.prototype, 'updateInterpreter', 'events');
    timeMethod(runtime.Game_Screen?.prototype, 'update', 'screen');
    for (const key of ['updateScene', 'changeScene', 'renderScene'] as const) {
      const original = manager[key];
      if (typeof original !== 'function') continue;
      const desc = Object.getOwnPropertyDescriptor(manager, key);
      if (desc && !desc.writable) continue;
      manager[key] = function (this: unknown) {
        const start = performance.now();
        if (key === 'updateScene') monitor.pictures.beginUpdate();
        try {
          return arguments.length ? original.apply(this, arguments) : original.call(this);
        } finally {
          const ms = performance.now() - start;
          if (key === 'updateScene') {
            monitor.pictures.endUpdate();
            monitor.frameLogic += ms;
            monitor.ticks++;
            if (ms >= monitor.longestTick) {
              monitor.longestTick = ms;
              monitor.scene = manager._scene?.constructor?.name || 'unknown';
            }
          }
          else if (key === 'changeScene') monitor.frameChange += ms;
          else monitor.frameRender += ms;
        }
      };
    }
  }

  recordUpload(duration: number, direct: boolean): void {
    this.uploads++;
    if (direct) this.direct++;
    this.uploadMs += duration;
    this.frameUploadMs += duration;
  }

  private detail(): string {
    const c = this.costs;
    return `scene=${this.scene || 'unknown'} ticks=${this.ticks} maxTickMs=${Math.round(this.longestTick)}` +
      ` active=${Number(this.messageActive)} messageMs=${Math.round(c.message)} drawMs=${Math.round(c.draw)}` +
      ` measureMs=${Math.round(c.measure)} eventsMs=${Math.round(c.events)} screenMs=${Math.round(c.screen)}`;
  }

  recordFrame(time: number): void {
    if (!Number.isFinite(time)) return;
    const delta = time - this.previousFrame;
    // Ignore suspends and resumed sessions, but retain visible stalls.
    if (this.previousFrame >= 0 && delta > 0 && delta < 2000) {
      this.frames++;
      this.elapsed += delta;
      if (delta > 25) {
        this.slow++;
        if (this.frameUploadMs >= 8) this.uploadSlowFrames++;
      }
      if (delta > this.longest) {
        this.worstDetail = this.detail();
        this.longest = delta;
        this.worstUploadMs = this.frameUploadMs;
        this.worstSync = this.frameSync;
        this.worstLogic = this.frameLogic;
        this.worstChange = this.frameChange;
        this.worstRender = this.frameRender;
      }
      if (this.messageActive && delta > this.longestDialogue) {
        this.longestDialogue = delta;
        this.dialogueDetail = `logicMs=${Math.round(this.frameLogic)} uploadMs=${Math.round(this.frameUploadMs)} ${this.detail()}`;
      }
    }
    this.frameUploadMs = 0;
    this.frameSync = this.frameLogic = this.frameChange = this.frameRender = 0;
    this.ticks = this.longestTick = 0;
    this.scene = '';
    this.messageActive = false;
    const c = this.costs;
    c.message = c.draw = c.measure = c.events = c.screen = 0;
    this.previousFrame = time;
  }

  installMemoryPressureGuard(maxTextureSize: number, log?: (line: string) => void): void {
    const g = globalThis as any;
    if (maxTextureSize > 0) g.__nxrpgMaxTextureSize = maxTextureSize;
    if (this.monitorId !== null) clearInterval(this.monitorId);
    this.monitorId = null;
    this.previousFrame = -1;
    this.frames = this.slow = this.longest = 0;
    this.elapsed = this.uploads = this.direct = this.uploadMs = this.frameUploadMs = this.worstUploadMs = this.uploadSlowFrames = 0;
    let peakJs = 0, peakNative = 0, peakExternal = 0;
    const sw = g.Switch;
    if (typeof sw?.memoryUsage !== 'function') return;
    let previousNative = 0;
    let previousGcUs = 0, previousGcCount = 0;
    let samples = 0, highSamples = 0, cooldown = 0, trims = 0;
    const mib = (bytes: number) => Math.round((bytes || 0) / 1048576);
    this.monitorId = setInterval(() => {
      try {
        const mem = sw.memoryUsage();
        if (!mem) return;
        peakJs = Math.max(peakJs, mib(mem.usedHeapSize));
        peakNative = Math.max(peakNative, mib(mem.nativeHeapUsed));
        peakExternal = Math.max(peakExternal, mib(mem.externalMemory));
        const js = mem.heapSizeLimit > 0 ? mem.usedHeapSize / mem.heapSizeLimit : 0;
        const native = mem.nativeHeapTotal > 0 ? mem.nativeHeapUsed / mem.nativeHeapTotal : 0;
        const spike = previousNative > 0 && native >= 0.60 &&
          mem.nativeHeapUsed - previousNative >= 256 * 1048576;
        previousNative = mem.nativeHeapUsed;
        if (this.vfs) {
          this.vfs.prefetchPaused = native >= 0.60 || js >= 0.80;
          if (this.vfs.prefetchPaused) this.vfs.clearPrefetch();
        }
        highSamples = js > 0.85 || native > 0.85 ? highSamples + 1 : 0;
        if (cooldown > 0) cooldown--;
        if ((spike || highSamples >= 2) && !cooldown) {
          // Keep active textures and cache identities intact. Pixi's collector
          // considers last use; never clear the global texture lookup table.
          const renderer = g.Graphics?._app?.renderer ?? g.Graphics?._renderer;
          const gc = renderer?.textureGC;
          if (typeof gc?.run === 'function' && Number.isFinite(gc.maxIdle) && gc.maxIdle > 0) {
            const old = gc.maxIdle;
            cooldown = 6;
            try {
              gc.maxIdle = Math.min(old, spike ? 300 : 600);
              gc.run();
              trims++;
            } finally { gc.maxIdle = old; }
          }
        }
        // First snapshot after 5 s, then at most one append per minute.
        if (samples++ % 12 === 0) {
          log?.(`[PERF] jsMiB=${mib(mem.usedHeapSize)}/${mib(mem.heapSizeLimit)} nativeMiB=${mib(mem.nativeHeapUsed)}/${mib(mem.nativeHeapTotal)} externalMiB=${mib(mem.externalMemory)} frames=${this.frames} over25ms=${this.slow} worstMs=${Math.round(this.longest)} trims=${trims}` +
            ` avgMs=${(this.elapsed / Math.max(1, this.frames)).toFixed(2)} uploads=${this.uploads} direct=${this.direct}` +
            ` uploadMs=${Math.round(this.uploadMs)} slowWithUpload8ms=${this.uploadSlowFrames} worstFrameUploadMs=${Math.round(this.worstUploadMs)}` +
            ` peakJsMiB=${peakJs} peakNativeMiB=${peakNative} peakExternalMiB=${peakExternal}` +
            ` syncReads=${this.syncReads} syncMs=${Math.round(this.syncMs)} asyncReads=${this.asyncReads} asyncMaxMs=${Math.round(this.asyncMaxMs)}` +
            ` images=${this.images} sharedImages=${this.sharedImages} imageReadyMaxMs=${Math.round(this.imageMaxMs)}` +
            ` prefetch=${this.vfs?.prefetches ?? 0} prefetchHits=${this.vfs?.prefetchHits ?? 0}` +
            ` gpuTints=${this.pictures.gpu} mergedTints=${this.pictures.merged} rasterTints=${this.pictures.raster}` +
            ` worst[${this.worstDetail}] dialogueMs=${Math.round(this.longestDialogue)} dialogue[${this.dialogueDetail}]` +
            ` worstSyncMs=${Math.round(this.worstSync)} worstLogicMs=${Math.round(this.worstLogic)} worstChangeMs=${Math.round(this.worstChange)} worstRenderMs=${Math.round(this.worstRender)}` +
            (typeof mem.gcTotalUs === 'number' ? ` gcCount=${mem.gcCount - previousGcCount} gcMs=${Math.round((mem.gcTotalUs - previousGcUs) / 1000)} sessionMaxGcMs=${Math.round(mem.gcMaxUs / 1000)}` : ''));
          previousGcUs = mem.gcTotalUs ?? 0;
          previousGcCount = mem.gcCount ?? 0;
          this.syncReads = this.asyncReads = this.syncMs = this.asyncMaxMs = 0;
          this.images = this.sharedImages = this.imageMaxMs = 0;
          if (this.vfs) this.vfs.prefetches = this.vfs.prefetchHits = 0;
          this.pictures.gpu = this.pictures.merged = this.pictures.raster = 0;
          this.worstDetail = this.dialogueDetail = '';
          this.longestDialogue = 0;
          this.worstSync = this.worstLogic = this.worstChange = this.worstRender = 0;
          this.elapsed = this.uploads = this.direct = this.uploadMs = this.worstUploadMs = this.uploadSlowFrames = 0;
          peakJs = peakNative = peakExternal = 0;
          this.frames = this.slow = this.longest = trims = 0;
        }
      } catch {
        // An unavailable metric or unsupported Pixi version must not stop play.
      }
    }, 5000);
  }
}
