type MapTiming = {
  began: number;
  created?: number;
  loaded?: number;
  loadWait?: number;
  onMapLoaded?: number;
  setup?: number;
  spriteset?: number;
  windows?: number;
  readyWait?: number;
  started?: number;
  startMs?: number;
};

// Measure known engine boundaries without replacing any scene logic. Nested
// buckets are inclusive: setup, spriteset and windows can overlap onMapLoaded.
export function observeMapTiming(runtime: any, log: (line: string) => void): void {
  const scene = runtime.Scene_Map?.prototype;
  if (!scene) return;
  const profiles = new WeakMap<object, MapTiming>();
  const renderers = new WeakSet<object>();
  let reports = 0;

  function wrap(target: any, key: string, invoke: (original: Function, self: any, args: any[]) => any) {
    const method = target?.[key];
    const own = target && Object.getOwnPropertyDescriptor(target, key);
    if (typeof method !== 'function' || (own ? !own.writable : !Object.isExtensible(target))) return false;
    try {
      target[key] = function (this: unknown, ...args: any[]) {
        return invoke(method, this, args);
      };
      return true;
    } catch {
      // Optional instrumentation must also tolerate locked plugin objects.
      return false;
    }
  }

  wrap(scene, 'create', (method, self, args) => {
    if (reports >= 24) return method.apply(self, args);
    const timing: MapTiming = { began: performance.now() };
    profiles.set(self, timing);
    const result = method.apply(self, args);
    timing.created = performance.now();
    return result;
  });
  wrap(scene, 'onMapLoaded', (method, self, args) => {
    const timing = profiles.get(self);
    if (!timing) return method.apply(self, args);
    const before = performance.now();
    if (timing.created !== undefined) timing.loadWait = before - timing.created;
    const result = method.apply(self, args);
    timing.loaded = performance.now();
    timing.onMapLoaded = timing.loaded - before;
    return result;
  });

  function stage(target: any, key: string, bucket: 'setup' | 'spriteset' | 'windows', current: (self: any) => any) {
    wrap(target, key, (method, self, args) => {
      const timing = profiles.get(current(self));
      if (!timing || timing.started !== undefined) return method.apply(self, args);
      const before = performance.now();
      const result = method.apply(self, args);
      timing[bucket] = (timing[bucket] ?? 0) + performance.now() - before;
      return result;
    });
  }
  stage(runtime.Game_Map?.prototype, 'setup', 'setup', () => runtime.SceneManager?._scene);
  stage(scene, 'createSpriteset', 'spriteset', self => self);
  stage(scene, 'createAllWindows', 'windows', self => self);

  wrap(scene, 'start', (method, self, args) => {
    const timing = profiles.get(self);
    if (!timing) return method.apply(self, args);
    const before = performance.now();
    if (timing.loaded !== undefined) timing.readyWait = before - timing.loaded;
    const result = method.apply(self, args);
    timing.started = performance.now();
    timing.startMs = timing.started - before;
    const renderer = runtime.Graphics?._app?.renderer ?? runtime.Graphics?._renderer;
    if (renderer && !renderers.has(renderer) && wrap(renderer, 'render', (draw, owner, drawArgs) => {
      const stage = runtime.SceneManager?._scene;
      const profile = drawArgs[0] === stage ? profiles.get(stage) : undefined;
      if (profile?.started === undefined) return draw.apply(owner, drawArgs);
      const before = performance.now();
      const frame = draw.apply(owner, drawArgs);
      const after = performance.now();
      profiles.delete(stage);
      if (reports++ < 24) {
        const ms = (value: number | undefined) => value === undefined ? '-' : Math.round(value);
        try {
          log(`[MAP] createMs=${ms(profile.created === undefined ? undefined : profile.created - profile.began)}` +
            ` loadWaitMs=${ms(profile.loadWait)} onMapLoadedMs=${ms(profile.onMapLoaded)}` +
            ` setupMs=${ms(profile.setup)} spritesetMs=${ms(profile.spriteset)} windowsMs=${ms(profile.windows)}` +
            ` readyWaitMs=${ms(profile.readyWait)} startMs=${ms(profile.startMs)}` +
            ` renderWaitMs=${ms(before - profile.started)} firstRenderCpuMs=${ms(after - before)}`);
        } catch { /* Reporting must not affect the rendered frame. */ }
      }
      return frame;
    })) renderers.add(renderer);
    return result;
  });
}
