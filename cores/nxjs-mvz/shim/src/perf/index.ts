import { UploadQueue } from './uploads';
import { WindowSkins } from './window-skins';
import { MvPass } from './mv';
import { BitmapReuse } from '../bitmap-cache';
import type { CaseInsensitiveVfsImpl } from '../vfs';
import { PicturePass } from './pictures';
import { observeMapTiming } from './map-timing';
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
  readonly queue = new UploadQueue();
  private maxFrameUploadMs = 0;
  readonly skins = new WindowSkins();
  readonly mv = new MvPass();
  private slowCommand = 0;
  private commandCode = 0;
  private maxLogicTick = 0;
  private tickAt = 0;
  private tickDetail = '';
  readonly bitmaps = new BitmapReuse();
  resources?: ReturnType<typeof import('../resources').installResources>;
  private sessionSrv: any = null;
  private monitorId: any = null;
  private mapLog?: (line: string) => void;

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
          if (next.code === 108 || next.code === 408 || next.code === 230 || next.code === 401) continue;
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
  private rasterUploads = 0;
  private rasterBytes = 0;
  private staticUploads = 0;
  private staticBytes = 0;
  private skippedUploads = 0;
  private skippedBytes = 0;
  private frameUploads = 0;
  private maxFrameUploads = 0;
  private maxUploadMs = 0;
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
  private playerPeak = 0;
  private playerDetail = '';
  private costs = { moving: 0, route: 0, collision: 0, followers: 0, interaction: 0, parallel: 0, message: 0, draw: 0, measure: 0, events: 0, screen: 0,
    sceneCreate: 0, terminate: 0, windowInit: 0, skin: 0, map: 0, mapMain: 0, mapScene: 0,
    plugin: 0, script: 0, pictures: 0, tint: 0, mapLoad: 0, mapEvents: 0, refresh: 0, player: 0, sprites: 0, lighting: 0, windows: 0, audio: 0, snapshot: 0, storage: 0 };
  private widthHits = 0;
  private widthMisses = 0;
  private readonly widths = new Map<string, number>();
  invalidateWidths() { this.widths.clear(); }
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
  // Private probe only: independent of both the rolling and short frame windows.
  private probe?: Record<string, number>;
  private frameWindow = { frames: 0, slow: 0, logic: 0, change: 0, render: 0 };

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
    if (runtime.__nxMapProbe === true) {
      this.probe = Object.create(null);
      runtime.__nxMapSample = () => {
        const sample = this.probe!;
        this.probe = Object.create(null);
        for (const k of Object.keys(sample)) sample[k] = Math.round(sample[k] * 100) / 100;
        return JSON.stringify(sample);
      };
    }
    this.pictures.install(runtime);
    if (this.mapLog) observeMapTiming(runtime, this.mapLog);
    // Inclusive timings may overlap. Keep only two snapshots per log interval,
    // so an unrelated scene transition cannot obscure a dialogue stall.
    const active = new Set<string>();
    function timeMethod(proto: any, key: string, bucket: keyof typeof monitor.costs) {
      const desc = proto && Object.getOwnPropertyDescriptor(proto, key);
      if (!desc?.writable || typeof desc.value !== 'function') return;
      const original = desc.value;
      proto[key] = function (this: any) {
        if (bucket === 'parallel' && !this._interpreter) return original.apply(this, arguments);
        if (bucket === 'collision' && this !== runtime.$gamePlayer) return original.apply(this, arguments);
        if (active.has(bucket)) return original.apply(this, arguments);
        active.add(bucket);
        if (bucket === 'message' && (this._textState || this.pause)) monitor.messageActive = true;
        const start = performance.now();
        try { return original.apply(this, arguments); }
        finally {
          active.delete(bucket);
          const elapsed = performance.now() - start;
          monitor.costs[bucket] += elapsed;
          const probe = monitor.probe;
          if (probe) probe[bucket] = (probe[bucket] ?? 0) + elapsed;
          if (bucket === 'message' && this._textState) monitor.messageActive = true;
        }
      };
    }
    // Only memoize the stock, side-effect-free MV implementation. Plugins
    // overriding measurement must still run on every invocation.
    const bitmap = runtime.Bitmap?.prototype;
    const measure = bitmap && Object.getOwnPropertyDescriptor(bitmap, 'measureTextWidth');
    const stock = 'function(text){varcontext=this._context;context.save();context.font=this._makeFontNameText();varwidth=context.measureText(text).width;context.restore();returnwidth;}';
    const mzStock = stock.replace('varcontext=this._context', 'constcontext=this.context').replace('varwidth=', 'constwidth=');
    if (measure?.writable && typeof measure.value === 'function' &&
        [stock, mzStock].includes(Function.prototype.toString.call(measure.value).replace(/\s/g, ''))) {
      bitmap.measureTextWidth = function (text: string) {
        if (typeof text !== 'string' || !text || text.length > 48 || typeof this._makeFontNameText !== 'function') {
          return measure.value.apply(this, arguments);
        }
        const font = this._makeFontNameText();
        if (typeof font !== 'string' || font.length > 128) return measure.value.apply(this, arguments);
        const key = `${font.length}:${font}${text}`;
        const cached = monitor.widths.get(key);
        if (cached !== undefined) { monitor.widthHits++; return cached; }
        const width = measure.value.apply(this, arguments);
        monitor.widthMisses++;
        if (Number.isFinite(width) && width > 0) {
          if (monitor.widths.size >= 1024) monitor.widths.clear();
          monitor.widths.set(key, width);
        }
        return width;
      };
    }
    for (const cls of [runtime.Scene_Base, runtime.Scene_MenuBase, runtime.Scene_Menu, runtime.Scene_Map,
      runtime.Scene_File, runtime.Scene_Load, runtime.Scene_Save, runtime.Scene_ItemBase]) {
      timeMethod(cls?.prototype, 'create', 'sceneCreate');
      timeMethod(cls?.prototype, 'terminate', 'terminate');
    }
    timeMethod(runtime.Window_Base?.prototype, 'initialize', 'windowInit');
    timeMethod(runtime.Window?.prototype, '_refreshAllParts', 'skin');
    timeMethod(runtime.Scene_Map?.prototype, 'update', 'mapScene');
    timeMethod(runtime.Scene_Map?.prototype, 'updateMain', 'mapMain');
    timeMethod(runtime.Scene_Map?.prototype, 'onMapLoaded', 'mapLoad');
    timeMethod(runtime.Game_Map?.prototype, 'update', 'map');
    timeMethod(runtime.Game_Interpreter?.prototype, 'pluginCommand', 'plugin');
    timeMethod(runtime.Game_Interpreter?.prototype, 'command355', 'script');
    timeMethod(runtime.Sprite?.prototype, '_executeTint', 'tint');
    timeMethod(runtime.Game_Screen?.prototype, 'updatePictures', 'pictures');
    const interpreter = runtime.Game_Interpreter?.prototype;
    const execute = Object.getOwnPropertyDescriptor(interpreter ?? {}, 'executeCommand');
    if (execute?.writable && typeof execute.value === 'function') {
      interpreter.executeCommand = function () {
        const code = this._list?.[this._index]?.code;
        const start = performance.now();
        try { return execute.value.apply(this, arguments); } finally {
          const ms = performance.now() - start;
          if (ms > monitor.slowCommand && Number.isInteger(code)) {
            monitor.slowCommand = ms;
            monitor.commandCode = code;
          }
        }
      };
    }
    timeMethod(runtime.Game_Map?.prototype, 'updateEvents', 'mapEvents');
    timeMethod(runtime.Game_Map?.prototype, 'refresh', 'refresh');
    timeMethod(runtime.Game_Player?.prototype, 'update', 'player');
    timeMethod(runtime.Game_Player?.prototype, 'moveByInput', 'moving');
    timeMethod(runtime.Game_Player?.prototype, 'updateNonmoving', 'interaction');
    timeMethod(runtime.Game_Character?.prototype, 'findDirectionTo', 'route');
    timeMethod(runtime.Game_CharacterBase?.prototype, 'isCollidedWithCharacters', 'collision');
    timeMethod(runtime.Game_Player?.prototype, 'isCollidedWithCharacters', 'collision');
    timeMethod(runtime.Game_Followers?.prototype, 'update', 'followers');
    timeMethod(runtime.Game_Event?.prototype, 'updateParallel', 'parallel');
    timeMethod(runtime.Game_CommonEvent?.prototype, 'update', 'parallel');
    if (this.probe) {
      const map = runtime.Game_Map?.prototype, event = runtime.Game_Event?.prototype;
      const update = map?.updateEvents;
      let round = 0, sampling = false, slow = false;
      // Time one complete update periodically, more often after a stall. All
      // detail buckets are inclusive and use eventSamples as denominator.
      if (typeof update === 'function') map.updateEvents = function (this: any) {
        const previous = sampling;
        sampling = (++round % (slow ? 8 : 32)) === 1;
        const start = performance.now(), p = monitor.probe!;
        if (sampling) {
          p.eventSamples = (p.eventSamples ?? 0) + 1;
          p.eventSlots = this._events?.length ?? 0;
          p.activeParallel = this._events?.reduce((n: number, e: any) => n + (e?._interpreter ? 1 : 0), 0) ?? 0;
          p.mapInterpreter = this._interpreter?._list ? 1 : 0;
        }
        try { return update.apply(this, arguments); }
        finally {
          if (!sampling) slow = performance.now() - start >= 20;
          sampling = previous;
        }
      };
      function detail(proto: any, name: string, key: string) {
        const original = proto?.[name];
        if (typeof original !== 'function') return;
        const count = key + 'Calls';
        proto[name] = function (this: any) {
          if (!sampling) return original.apply(this, arguments);
          const p = monitor.probe!, start = performance.now();
          try { return original.apply(this, arguments); }
          finally {
            const ms = performance.now() - start;
            p[key] = (p[key] ?? 0) + ms;
            p[count] = (p[count] ?? 0) + 1;
            if (key === 'eventUpdate' && ms > (p.slowestEventMs ?? 0)) {
              p.slowestEventMs = ms;
              p.slowestEventId = this._eventId ?? 0;
            }
          }
        };
      }
      detail(map, 'isAnyEventStarting', 'startScan');
      for (const [name, key] of [['update', 'eventUpdate'], ['updateSelfMovement', 'selfMove'],
        ['updateChaseMovement', 'chase'], ['updateReturnPhase', 'returnMove'], ['sensorUpdate', 'sensor'],
        ['refresh', 'eventRefresh'], ['updateParallel', 'eventParallel'], ['updateRoutineMove', 'routine'],
        ['isCollidedWithCharacters', 'eventCollision'], ['findDirectionTo', 'eventRoute']]) detail(event, name, key);
      for (const [obj, method, bucket] of [[runtime.LZString, 'compressToBase64', 'compression'],
        [runtime.JsonEx, 'stringify', 'serialize']]) {
        const fn = obj?.[method];
        if (typeof fn !== 'function') continue;
        obj[method] = function (this: any) {
          const start = performance.now();
          try { return fn.apply(this, arguments); }
          finally {
            const p = monitor.probe!;
            p[bucket] = (p[bucket] ?? 0) + performance.now() - start;
          }
        };
      }
    }
    // Lightmask is often private to the plugin. Instrument its instance once,
    // only for the standalone probe, without changing when the mask updates.
    const spriteset = runtime.Spriteset_Map?.prototype;
    if (this.probe && typeof spriteset?.createLightmask === 'function' &&
        Object.getOwnPropertyDescriptor(spriteset, 'createLightmask')?.writable) {
      const create = spriteset.createLightmask, seen = new WeakSet<object>();
      spriteset.createLightmask = function () {
        const result = create.apply(this, arguments);
        const mask = this._lightmask;
        if (typeof mask?.update === 'function' && !seen.has(mask) && Object.isExtensible(mask) &&
            !Object.hasOwn(mask, 'update')) {
          seen.add(mask);
          Object.defineProperty(mask, 'update', { configurable: true, writable: true, value: mask.update });
          timeMethod(mask, 'update', 'lighting');
        }
        return result;
      };
    }
    timeMethod(runtime.Spriteset_Map?.prototype, 'update', 'sprites');
    timeMethod(runtime.WindowLayer?.prototype, 'update', 'windows');
    timeMethod(runtime.AudioManager, 'playSe', 'audio');
    timeMethod(runtime.Bitmap, 'snap', 'snapshot');
    timeMethod(runtime.StorageManager, 'load', 'storage');
    timeMethod(runtime.StorageManager, 'save', 'storage');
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
        const graphics = key === 'renderScene' && monitor.probe ? runtime.Graphics : undefined;
        const before = graphics?.frameCount;
        if (key === 'updateScene') monitor.pictures.beginUpdate();
        try {
          const previous = manager._scene;
          const result = arguments.length ? original.apply(this, arguments) : original.call(this);
          if (key === 'changeScene' && previous !== manager._scene) monitor.queue.clear();
          if (key === 'renderScene' && monitor.queue.size) {
            const spent = monitor.frameLogic + monitor.frameChange + performance.now() - start;
            monitor.queue.drain(runtime.Graphics?._renderer, monitor.frameUploadMs >= 2 || spent >= 10,
              Math.min(10 - spent, 2 - monitor.frameUploadMs));
          }
          return result;
        } finally {
          const ms = performance.now() - start;
          const probe = monitor.probe;
          if (probe) {
            probe[key] = (probe[key] ?? 0) + ms;
            if (key === 'updateScene') probe.steps = (probe.steps ?? 0) + 1;
            if (graphics && graphics.frameCount !== before) {
              if (graphics._rendered === true) probe.drawn = (probe.drawn ?? 0) + 1;
              if (graphics._rendered === false) probe.skipped = (probe.skipped ?? 0) + 1;
            }
          }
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

  recordUpload(duration: number, direct: boolean, status = 0, bytes = 0): void {
    // JSC nativeImage returns 1 for canvas, 2 for static and 3 for unchanged.
    // Do not change the legacy monitor or its upload budget in a profiling run.
    if (this.probe) {
      if (status === 3) this.probe.unchanged = (this.probe.unchanged ?? 0) + 1;
      else {
        this.probe.uploads = (this.probe.uploads ?? 0) + 1;
        this.probe.uploadMs = (this.probe.uploadMs ?? 0) + duration;
        this.probe.sourceBytes = (this.probe.sourceBytes ?? 0) + bytes;
      }
    }
    if (status === 2) {
      this.skippedUploads++;
      this.skippedBytes += bytes;
      return;
    }
    if (status === 3) { this.rasterUploads++; this.rasterBytes += bytes; }
    if (status === 1) { this.staticUploads++; this.staticBytes += bytes; }
    this.maxFrameUploads = Math.max(this.maxFrameUploads, ++this.frameUploads);
    this.maxUploadMs = Math.max(this.maxUploadMs, duration);
    this.uploads++;
    if (direct) this.direct++;
    this.uploadMs += duration;
    this.frameUploadMs += duration;
    this.maxFrameUploadMs = Math.max(this.maxFrameUploadMs, this.frameUploadMs);
  }

  private detail(): string {
    const c = this.costs;
    return `scene=${this.scene || 'unknown'} ticks=${this.ticks} maxTickMs=${Math.round(this.longestTick)}` +
      ` active=${Number(this.messageActive)} messageMs=${Math.round(c.message)} drawMs=${Math.round(c.draw)}` +
      ` measureMs=${Math.round(c.measure)} eventsMs=${Math.round(c.events)} screenMs=${Math.round(c.screen)}` +
      ` mapEventsMs=${Math.round(c.mapEvents)} refreshMs=${Math.round(c.refresh)} playerMs=${Math.round(c.player)}` +
      ` moveInputMs=${Math.round(c.moving)} routeMs=${Math.round(c.route)} collisionMs=${Math.round(c.collision)} followersMs=${Math.round(c.followers)}` +
      ` interactMs=${Math.round(c.interaction)} parallelMs=${Math.round(c.parallel)}` +
      ` spritesMs=${Math.round(c.sprites)} windowsMs=${Math.round(c.windows)} audioMs=${Math.round(c.audio)}` +
      ` createMs=${Math.round(c.sceneCreate)} terminateMs=${Math.round(c.terminate)} windowInitMs=${Math.round(c.windowInit)} skinMs=${Math.round(c.skin)}` +
      ` mapSceneMs=${Math.round(c.mapScene)} mapMainMs=${Math.round(c.mapMain)} mapMs=${Math.round(c.map)} mapLoadMs=${Math.round(c.mapLoad)}` +
      ` pluginMs=${Math.round(c.plugin)} scriptMs=${Math.round(c.script)} picturesMs=${Math.round(c.pictures)} tintMs=${Math.round(c.tint)}` +
      ` snapshotMs=${Math.round(c.snapshot)} storageMs=${Math.round(c.storage)}`;
  }

  recordFrame(time: number): void {
    if (!Number.isFinite(time)) return;
    const delta = time - this.previousFrame;
    // Ignore suspends and resumed sessions, but retain visible stalls.
    if (this.previousFrame >= 0 && delta > 0 && delta < 2000) {
      this.frames++;
      this.elapsed += delta;
      const window = this.frameWindow;
      window.frames++;
      window.logic += this.frameLogic;
      window.change += this.frameChange;
      window.render += this.frameRender;
      if (delta > 25) {
        this.slow++;
        window.slow++;
        if (this.frameUploadMs >= 8) this.uploadSlowFrames++;
      }
      if (this.longestTick > this.maxLogicTick) {
        this.maxLogicTick = this.longestTick;
        this.tickAt = Date.now();
        this.tickDetail = this.detail();
      }
      if (this.costs.player > this.playerPeak) {
        this.playerPeak = this.costs.player;
        this.playerDetail = this.detail();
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
    this.queue.beginFrame();
    this.frameUploads = 0;
    this.frameUploadMs = 0;
    this.frameSync = this.frameLogic = this.frameChange = this.frameRender = 0;
    this.ticks = this.longestTick = 0;
    this.scene = '';
    this.messageActive = false;
    const c = this.costs;
    c.moving = c.route = c.collision = c.followers = c.interaction = c.parallel = 0;
    c.sceneCreate = c.terminate = c.windowInit = c.skin = c.map = c.mapMain = c.mapScene = 0;
    c.plugin = c.script = c.pictures = c.tint = c.mapLoad = 0;
    c.mapEvents = c.refresh = c.player = c.sprites = c.lighting = c.windows = c.audio = c.snapshot = c.storage = 0;
    c.message = c.draw = c.measure = c.events = c.screen = 0;
    this.previousFrame = time;
  }

  installMemoryPressureGuard(maxTextureSize: number, log?: (line: string) => void): void {
    this.mapLog = log;
    const g = globalThis as any;
    if (maxTextureSize > 0) g.__nxrpgMaxTextureSize = maxTextureSize;
    if (this.monitorId !== null) clearInterval(this.monitorId);
    this.monitorId = null;
    this.previousFrame = -1;
    this.frames = this.slow = this.longest = 0;
    this.rasterUploads = this.rasterBytes = this.staticUploads = this.staticBytes = this.skippedUploads = this.skippedBytes = 0;
    this.maxUploadMs = this.frameUploads = this.maxFrameUploads = 0;
    this.elapsed = this.uploads = this.direct = this.uploadMs = this.frameUploadMs = this.worstUploadMs = this.uploadSlowFrames = 0;
    let peakJs = 0, peakNative = 0, peakExternal = 0;
    const sw = g.Switch;
    if (typeof sw?.memoryUsage !== 'function') return;
    let previousNative = 0;
    let previousGcUs = 0, previousGcCount = 0;
    let samples = 0, highSamples = 0, cooldown = 0, trims = 0;
    let windowAt = performance.now(), shortWindows = 0;
    let previousPresents = 0, previousSwapUs = 0, previousNoDrawUs = 0, previousSwapFailures = 0;
    this.frameWindow = { frames: 0, slow: 0, logic: 0, change: 0, render: 0 };
    const mib = (bytes: number) => Math.round((bytes || 0) / 1048576);
    this.monitorId = setInterval(() => {
      try {
        const perfReport = (samples + 1) % 60 === 5;
        const mem = sw.memoryUsage(perfReport);
        if (!mem) return;
        const now = performance.now();
        const wall = now - windowAt;
        if (log && wall >= 5000 && (shortWindows < 12 || perfReport)) {
          const w = this.frameWindow;
          const presents = mem.totalPresents - previousPresents;
          let native = '';
          if (Number.isFinite(presents) && presents >= 0) {
            native += ` presents=${presents} presentFps=${(presents * 1000 / wall).toFixed(2)}`;
            previousPresents = mem.totalPresents;
          }
          if (Number.isFinite(mem.webglSwapUs)) {
            native += ` swapMs=${Math.round((mem.webglSwapUs - previousSwapUs) / 1000)}` +
              ` noDrawSleepMs=${Math.round((mem.webglNoDrawUs - previousNoDrawUs) / 1000)}` +
              ` swapFailures=${mem.webglSwapFailures - previousSwapFailures}`;
            previousSwapUs = mem.webglSwapUs;
            previousNoDrawUs = mem.webglNoDrawUs;
            previousSwapFailures = mem.webglSwapFailures;
          }
          const scene = g.SceneManager?._scene?.constructor?.name || 'unknown';
          log(`[FRAME] endingScene=${scene} wallMs=${Math.round(wall)} frames=${w.frames} over25ms=${w.slow}` +
            ` updateMs=${Math.round(w.logic)} changeMs=${Math.round(w.change)} renderMs=${Math.round(w.render)}${native}`);
          shortWindows++;
          windowAt = now;
          this.frameWindow = { frames: 0, slow: 0, logic: 0, change: 0, render: 0 };
        }
        peakJs = Math.max(peakJs, mib(mem.usedHeapSize));
        peakNative = Math.max(peakNative, mib(mem.nativeHeapUsed));
        peakExternal = Math.max(peakExternal, mib(mem.externalMemory));
        const js = mem.heapSizeLimit > 0 ? mem.usedHeapSize / mem.heapSizeLimit : 0;
        const native = mem.nativeHeapTotal > 0 ? mem.nativeHeapUsed / mem.nativeHeapTotal : 0;
        const spike = previousNative > 0 && native >= 0.60 &&
          mem.nativeHeapUsed - previousNative >= 256 * 1048576;
        previousNative = mem.nativeHeapUsed;
        const imageMiB = mib(mem.imageBytes), canvasMiB = mib(mem.canvasBytes);
        const pixelPressure = imageMiB + canvasMiB >= 192;
        if (this.vfs) {
          this.vfs.prefetchPaused = pixelPressure || native >= 0.60 || js >= 0.80;
          if (this.vfs.prefetchPaused) this.vfs.clearPrefetch();
        }
        const renderer = g.Graphics?._app?.renderer ?? g.Graphics?._renderer;
        const textures = renderer?.textureManager?._managedTextures ?? renderer?.texture?.managedTextures;
        let pixels = 0;
        if (Array.isArray(textures)) for (const t of textures) {
          if (t && !t._glRenderTargets && !t.framebuffer) pixels += (t.realWidth || t.width || 0) * (t.realHeight || t.height || 0);
        }
        const textureMiB = mib(pixels * 4);
        const high = native >= 0.6 || js >= 0.8 || textureMiB >= 128 || pixelPressure;
        this.queue.pressure(high);
        // A busy map can exceed the prefetch threshold continuously. Keep
        // the bounded 4 MiB snapshot cache until actual memory pressure.
        this.skins.pressure(native >= 0.6 || js >= 0.8 || textureMiB >= 128 || imageMiB + canvasMiB >= 512);
        this.bitmaps.pressure(native, js, textureMiB, imageMiB, canvasMiB);
        highSamples = js > 0.85 || native >= 0.68 || textureMiB >= 256 ? highSamples + 1 : 0;
        if (cooldown > 0) cooldown--;
        if ((spike || highSamples >= 2) && !cooldown) {
          // Keep active textures and cache identities intact. Pixi's collector
          // considers last use; never clear the global texture lookup table.
          const gc = renderer?.textureGC;
          if (typeof gc?.run === 'function' && Number.isFinite(gc.maxIdle) && gc.maxIdle > 0) {
            const old = gc.maxIdle;
            cooldown = 30;
            try {
              gc.maxIdle = Math.min(old, native >= 0.89 ? 60 : native >= 0.8 ? 150 : spike ? 300 : 600);
              gc.run();
              trims++;
            } finally { gc.maxIdle = old; }
          }
        }
        // First snapshot after 5 s, then at most one append per minute.
        if (++samples % 60 === 5) {
          log?.(`[PERF] core=nxjs-mvz jsMiB=${mib(mem.usedHeapSize)}/${mib(mem.heapSizeLimit)} nativeMiB=${mib(mem.nativeHeapUsed)}/${mib(mem.nativeHeapTotal)} externalMiB=${mib(mem.externalMemory)} frames=${this.frames} over25ms=${this.slow} worstMs=${Math.round(this.longest)} trims=${trims}` +
            ` heapMode=${mem.heapDynamic ? 'grow' : 'fixed'} committedMiB=${mib(mem.heapCommitted)} growths=${mem.heapGrowths ?? 0} growFails=${mem.heapFailures ?? 0}` +
            ` presents=${mem.presents ?? 0} presentSamples=${mem.presentSamples ?? 0} presentFps=${(mem.presentFps100 ?? 0)/100} low1Fps=${(mem.presentLow100 ?? 0)/100}` +
            ` p95Ms=${(mem.presentP95Us ?? 0)/1000} p99Ms=${(mem.presentP99Us ?? 0)/1000} presentOver25=${mem.presentSlow ?? 0} presentGaps=${mem.presentGaps ?? 0}` +
            ` mvSkipped=${this.mv.skipped} mvSkipAvoided=${this.mv.prevented} pressureIdle=${mem.pressureIdle ?? 0}` +
            ` partialUploads=${mem.partialUploads ?? 0} savedRowBytes=${mem.savedRowBytes ?? 0} warmOverruns=${this.queue.overruns} warmMaxMs=${Math.round(this.queue.maxWarmMs)}` +
            ` lazyScans=${this.vfs?.lazyScans ?? 0} lazyScanMaxMs=${Math.round(this.vfs?.lazyScanMaxMs ?? 0)} readWaitPeakMs=${Math.round(this.vfs?.readWaitMaxMs ?? 0)} imageWaitPeakMs=${Math.round(this.vfs?.imageWaitMaxMs ?? 0)} decodePeakMs=${Math.round(this.vfs?.decodeMaxMs ?? 0)} blobImages=${this.vfs?.blobImages ?? 0} trackedTextures=${this.bitmaps.trackedTextures} orphanMiB=${Math.round(this.bitmaps.orphanMiB)}` +
            ` avgMs=${(this.elapsed / Math.max(1, this.frames)).toFixed(2)} uploads=${this.uploads} direct=${this.direct}` +
            ` uploadMs=${Math.round(this.uploadMs)} slowWithUpload8ms=${this.uploadSlowFrames} worstFrameUploadMs=${Math.round(this.worstUploadMs)}` +
            ` rasterUploads=${this.rasterUploads} rasterBytes=${this.rasterBytes} staticUploads=${this.staticUploads} staticBytes=${this.staticBytes} skippedUploads=${this.skippedUploads} skippedBytes=${this.skippedBytes}` +
            ` maxFrameUploadMs=${Math.round(this.maxFrameUploadMs)} uploadQueue=${this.queue.size} queuePeak=${this.queue.peak} warmed=${this.queue.warmed} warmDeferred=${this.queue.deferred} queueMerged=${this.queue.merged} queueDropped=${this.queue.discarded}` +
            ` maxFrameUploads=${this.maxFrameUploads} maxUploadMs=${Math.round(this.maxUploadMs)}` +
            ` peakJsMiB=${peakJs} peakNativeMiB=${peakNative} peakExternalMiB=${peakExternal}` +
            ` peakCanvasMiB=${mib(mem.canvasPeakBytes)} bitmapBudgetMiB=${mib(this.bitmaps.budgetBytes)}` +
            ` directImages=${this.vfs?.directImages ?? 0} directImageBytes=${this.vfs?.directImageBytes ?? 0}` +
            ` peakImageMiB=${mib(mem.imagePeakBytes)} imageCloses=${mem.imageCloses ?? 0} retiredImageMiB=${mib(mem.imageRetiredBytes)}` +
            ` expiredBitmaps=${this.bitmaps.expired} cacheDroppedMiB=${mib(this.bitmaps.droppedBytes)} gpuDrops=${this.bitmaps.gpuDrops}` +
            ` imageMiB=${mib(mem.imageBytes)} canvasMiB=${mib(mem.canvasBytes)} skiaMiB=${mib(mem.skiaBytes)} pcmMiB=${mib(mem.pcmBytes)} textureEstimateMiB=${textureMiB} rasterRetries=${mem.rasterRetries ?? 0}` +
            ` menuRepeatAvgMs=${Math.round((this.resources?.menuRepeatTotal ?? 0) / Math.max(1, (this.resources?.menuCount ?? 0) - 1))} skinHits=${this.skins.skinHits} paletteHits=${this.skins.paletteHits} reusedContents=${this.skins.reusedContents}` +
            ` menuCount=${this.resources?.menuCount ?? 0} menuFirstMs=${this.resources?.menuFirst ?? 0} menuMaxMs=${this.resources?.menuMax ?? 0} menuHeapMiB=${this.resources?.menuFirstHeap ?? 0}/${this.resources?.menuLastHeap ?? 0}` +
            ` menuMs=${this.resources?.menuMs ?? 0} menuDeferred=${this.resources?.deferred ?? 0} menuDemanded=${this.resources?.demanded ?? 0} deferredBacks=${this.resources?.backs ?? 0}` +
            ` bgmErrors=${this.resources?.failed ?? 0} bgmRetries=${this.resources?.retries ?? 0} bgmRecovered=${this.resources?.recovered ?? 0}` +
            ` syncReads=${this.syncReads} syncMs=${Math.round(this.syncMs)} asyncReads=${this.asyncReads} asyncMaxMs=${Math.round(this.asyncMaxMs)}` +
            ` images=${this.images} sharedImages=${this.sharedImages} imageReadyMaxMs=${Math.round(this.imageMaxMs)}` +
            ` bitmapHits=${this.bitmaps.hits} bitmapReused=${this.bitmaps.reused} textureReused=${this.bitmaps.resident} bitmapEvicted=${this.bitmaps.evicted}` +
            ` textureGrace=${this.bitmaps.protectedTextures} idleSlices=${mem.idleSlices ?? 0} idleUs=${mem.idleUs ?? 0} idleMaxUs=${mem.idleMaxUs ?? 0}` +
            ` bitmapPoolBytes=${this.bitmaps.bytes} fileDecodes=${this.bitmaps.decoded} repeatDecodes=${this.bitmaps.repeats}` +
            ` widthHits=${this.widthHits} widthMisses=${this.widthMisses}` +
            ` prefetch=${this.vfs?.prefetches ?? 0} prefetchHits=${this.vfs?.prefetchHits ?? 0}` +
            ` portraitHits=${this.bitmaps.portraitHits} portraitMisses=${this.bitmaps.portraitMisses} weakHits=${this.bitmaps.weakHits}` +
            ` pictureLoads=${this.pictures.switches} pictureLoadMaxMs=${Math.round(this.pictures.switchMaxMs)} sameTone=${this.pictures.equalTone}` +
            ` gpuTints=${this.pictures.gpu} mergedTints=${this.pictures.merged} rasterTints=${this.pictures.raster}` +
            ` skinBytes=${this.skins.templateBytes} peakSkinBytes=${this.skins.peakTemplateBytes} skinRecycled=${this.skins.recycled} freshCanvas=${this.resources?.freshCanvas ?? 0} mapWindowBuilds=${this.skins.mapBuilds} mapWindowMaxMs=${Math.round(this.skins.mapBuildMaxMs)} emptyDeferred=${this.skins.emptyDeferred} cursorDeferred=${this.skins.cursorDeferred} mapSkinMerged=${this.skins.mapMerged} skinDeferred=${this.skins.deferred} skinPainted=${this.skins.painted} skinMerged=${this.skins.merged}` +
            ` pacedFrames=${this.mv.paced} queuedTicks=${this.mv.queued} maxTicks=${this.mv.maxTicks} directBlits=${this.mv.directBlits} emptyParts=${this.mv.emptyParts} idlePictures=${this.mv.idlePictures} tintSized=${this.mv.tintSized}` +
            ` commandCode=${this.commandCode} maxCommandMs=${Math.round(this.slowCommand)}` +
            ` worst[${this.worstDetail}] dialogueMs=${Math.round(this.longestDialogue)} dialogue[${this.dialogueDetail}]` +
            ` tickEndMs=${this.tickAt} gcEpochMs=${mem.gcEpochMs ?? 0} gcFrame=${mem.gcFrame ?? 0} gcType=${mem.gcType ?? 0} gcFlags=${mem.gcFlags ?? 0}` +
            ` gcNativeMiB=${mib(mem.gcBefore)}/${mib(mem.gcAfter)} gcJsMiB=${mib(mem.gcJsBefore)}/${mib(mem.gcJsAfter)}` +
            ` playerFrame[${this.playerDetail}]` +
            ` tickFrame[${this.tickDetail}] worstSyncMs=${Math.round(this.worstSync)} worstLogicMs=${Math.round(this.worstLogic)} worstChangeMs=${Math.round(this.worstChange)} worstRenderMs=${Math.round(this.worstRender)}` +
            (typeof mem.gcTotalUs === 'number' ? ` gcCount=${mem.gcCount - previousGcCount} gcMs=${Math.round((mem.gcTotalUs - previousGcUs) / 1000)} sessionMaxGcMs=${Math.round(mem.gcMaxUs / 1000)}` : ''));
          previousGcUs = mem.gcTotalUs ?? 0;
          previousGcCount = mem.gcCount ?? 0;
          this.syncReads = this.asyncReads = this.syncMs = this.asyncMaxMs = 0;
          this.images = this.sharedImages = this.imageMaxMs = 0;
          if (this.vfs) this.vfs.prefetches = this.vfs.prefetchHits = 0;
          this.widthHits = this.widthMisses = 0;
          this.maxFrameUploadMs = 0;
          this.mv.skipped = this.mv.prevented = this.queue.maxWarmMs = 0;
          this.queue.peak = this.queue.size;
          this.mv.paced = this.mv.maxTicks = this.mv.directBlits = this.mv.emptyParts = this.mv.idlePictures = this.mv.tintSized = 0;
          this.slowCommand = this.commandCode = this.maxLogicTick = 0;
          this.playerPeak = 0; this.playerDetail = '';
          this.tickAt = 0;
          this.tickDetail = '';
          this.pictures.switches = this.pictures.switchMaxMs = this.pictures.equalTone = 0;
          this.pictures.gpu = this.pictures.merged = this.pictures.raster = 0;
          this.worstDetail = this.dialogueDetail = '';
          this.longestDialogue = 0;
          this.worstSync = this.worstLogic = this.worstChange = this.worstRender = 0;
          this.rasterUploads = this.rasterBytes = this.staticUploads = this.staticBytes = this.skippedUploads = this.skippedBytes = 0;
          this.maxUploadMs = this.frameUploads = this.maxFrameUploads = 0;
          this.elapsed = this.uploads = this.direct = this.uploadMs = this.worstUploadMs = this.uploadSlowFrames = 0;
          peakJs = peakNative = peakExternal = 0;
          this.frames = this.slow = this.longest = trims = 0;
        }
      } catch {
        // An unavailable metric or unsupported Pixi version must not stop play.
      }
    }, 1000);
  }
}
