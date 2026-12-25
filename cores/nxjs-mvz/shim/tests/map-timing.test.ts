import { afterEach, expect, it, vi } from 'vitest';
import { observeMapTiming } from '../src/perf/map-timing';

afterEach(() => vi.restoreAllMocks());

it('reports map phases once, on the first successful screen render of each map', () => {
  let clock = 0;
  vi.spyOn(performance, 'now').mockImplementation(() => clock);
  const manager: { _scene?: Scene } = {};
  class GameMap {
    setup(id: number) { clock += 20; return id; }
  }
  const map = new GameMap();
  class Scene {
    create() { clock += 6; }
    onMapLoaded() { map.setup(3); this.createSpriteset(); this.createAllWindows(); clock += 9; }
    createSpriteset() { clock += 52; }
    createAllWindows() { clock += 61; }
    start() { clock += 3; }
  }
  const failure = new Error('render failure');
  const renderer = {
    render(stage: unknown, fails?: boolean) {
      expect(this).toBe(renderer);
      if (fails) throw failure;
      clock += 7;
      return stage;
    },
  };
  const log = vi.fn();
  observeMapTiming({ Scene_Map: Scene, Game_Map: GameMap, SceneManager: manager, Graphics: { _renderer: renderer } }, log);

  const scene = new Scene();
  manager._scene = scene;
  scene.create();
  clock += 40;
  scene.onMapLoaded();
  clock += 30;
  scene.start();
  expect(log).not.toHaveBeenCalled();
  renderer.render({});
  expect(() => renderer.render(scene, true)).toThrow(failure);
  expect(log).not.toHaveBeenCalled();
  expect(renderer.render(scene)).toBe(scene);
  expect(log).toHaveBeenCalledTimes(1);
  expect(log).toHaveBeenCalledWith('[MAP] createMs=6 loadWaitMs=40 onMapLoadedMs=142 setupMs=20 spritesetMs=52 windowsMs=61 readyWaitMs=30 startMs=3 renderWaitMs=7 firstRenderCpuMs=7');
  renderer.render(scene);
  expect(log).toHaveBeenCalledTimes(1);

  const next = new Scene();
  manager._scene = next;
  next.create();
  next.onMapLoaded();
  next.start();
  expect(renderer.render(next)).toBe(next);
  expect(log).toHaveBeenCalledTimes(2);
});
