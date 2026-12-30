import { afterEach, expect, it, vi } from 'vitest';
import { PerformanceControllerImpl } from '../src/perf';

afterEach(() => {
  vi.useRealTimers();
  vi.unstubAllGlobals();
});

it('logs short frame windows without consuming the rolling presentation sample', () => {
  vi.useFakeTimers({ toFake: ['setInterval', 'clearInterval', 'performance'] });
  let reads = 0;
  const memoryUsage = vi.fn((_consume: boolean) => {
    reads++;
    return {
      totalPresents: reads * 20,
      webglSwapUs: reads * 200_000,
      webglNoDrawUs: reads * 100_000,
      webglSwapFailures: 0,
    };
  });
  vi.stubGlobal('Switch', { memoryUsage });
  vi.stubGlobal('SceneManager', { _scene: { constructor: { name: 'Scene_Map' } } });
  const perf = new PerformanceControllerImpl();
  const lines: string[] = [];
  perf.installMemoryPressureGuard(0, line => lines.push(line));
  perf.recordFrame(0);
  perf.recordFrame(17);
  perf.recordFrame(51);
  vi.advanceTimersByTime(5_000);
  perf.recordFrame(68);
  vi.advanceTimersByTime(5_000);

  const minutes = lines.filter(line => line.startsWith('[PERF]'));
  const windows = lines.filter(line => line.startsWith('[FRAME]'));
  expect(minutes).toHaveLength(1);
  expect(windows).toHaveLength(2);
  expect(windows[0]).toContain('endingScene=Scene_Map wallMs=5000 frames=2 over25ms=1');
  expect(windows[1]).toContain('endingScene=Scene_Map wallMs=5000 frames=1 over25ms=0');
  for (const line of windows) {
    expect(line).toContain('presents=100 presentFps=20.00 swapMs=1000 noDrawSleepMs=500 swapFailures=0');
  }
  expect(memoryUsage.mock.calls.flat()).toEqual([
    false, false, false, false, true, false, false, false, false, false,
  ]);
});

it('profiles actual MV draws and skips independently of the rolling window', () => {
  const graphics = { frameCount: 0, _rendered: false };
  const runtime: any = { __nxMapProbe: true, Graphics: graphics };
  const manager = {
    renderScene(draw?: boolean) {
      if (draw === undefined) return;
      graphics.frameCount++;
      graphics._rendered = draw;
    },
    updateScene() { return 42; },
  };
  const perf = new PerformanceControllerImpl();
  perf.observeScene(manager, runtime);
  expect(manager.updateScene()).toBe(42);
  manager.renderScene(true);
  manager.renderScene(false);
  manager.renderScene();
  perf.recordUpload(2, true, 1, 4096);
  perf.recordUpload(3, true, 2, 4096);
  perf.recordUpload(4, true, 3, 4096);
  perf.recordFrame(17);
  expect(JSON.parse(runtime.__nxMapSample())).toMatchObject({
    drawn: 1, skipped: 1, steps: 1, uploads: 2, uploadMs: 5, sourceBytes: 8192, unchanged: 1,
  });
  expect(JSON.parse(runtime.__nxMapSample())).toEqual({});
  const plain = {};
  new PerformanceControllerImpl().observeScene({}, plain);
  expect(plain).not.toHaveProperty('__nxMapSample');
});
