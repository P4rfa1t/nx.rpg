import { it, expect, vi } from 'vitest';
import { UploadQueue } from '../src/perf/uploads';

function image() {
  const src = { nativeImg: {}, complete: true, width: 512, height: 512 };
  return { _loadingState: 'loaded', _image: src, __canvas: null as any,
    __baseTexture: { source: src, _glTextures: {} as any, _destroyed: false, hasLoaded: true } };
}
function setup() {
  const queue = new UploadQueue();
  const renderer = { gl: {}, CONTEXT_UID: 1, textureManager: {}, bindTexture: vi.fn((t: any) => { t._glTextures[1] = {}; }) };
  return { queue, renderer };
}

it('merges preloads, gives visible binds priority and limits bursts', () => {
  const { queue, renderer } = setup();
  const sources = Array.from({ length: 5 }, image);
  sources.forEach(b => queue.offer(b)); queue.offer(sources[0]);
  queue.drain(renderer, true); expect(renderer.bindTexture).not.toHaveBeenCalled();
  renderer.bindTexture(sources[0].__baseTexture);
  queue.drain(renderer, false);
  expect(queue.warmed).toBeLessThanOrEqual(2);
  expect(queue.merged).toBe(1);
  for (let i = 0; i < 5; i++) queue.drain(renderer, false);
  expect(renderer.bindTexture).toHaveBeenCalledTimes(5);
  expect(queue.size).toBe(0);
});

it('drops stale, destroyed and mutable jobs, clears on pressure and scene change', () => {
  const { queue, renderer } = setup();
  const sources = Array.from({ length: 3 }, image);
  sources.forEach(b => queue.offer(b));
  sources[0]._image.nativeImg = {}; sources[1].__baseTexture._destroyed = true; sources[2].__canvas = {};
  queue.drain(renderer, false);
  expect(renderer.bindTexture).not.toHaveBeenCalled();
  queue.offer(image()); queue.clear(); queue.offer(image()); queue.pressure(true); queue.offer(image());
  expect(queue.size).toBe(0);
});

it('backs off after an overrun and excludes large textures from speculative binding', () => {
  const { queue, renderer } = setup();
  const [a,b,large] = [image(), image(), image()];
  large._image.width = 2048;
  queue.offer(large); queue.offer(a); queue.offer(b);
  expect(queue.size).toBe(2);
  let time = 0;
  const clock = vi.spyOn(performance, 'now').mockImplementation(() => time);
  try {
    renderer.bindTexture.mockImplementation(() => { time += 12; });
    queue.drain(renderer, false);
    for (let i = 0; i < 60; i++) queue.drain(renderer, false);
    expect([queue.warmed, queue.overruns, queue.size]).toEqual([1,1,1]);
    queue.drain(renderer, false);
    expect(queue.warmed).toBe(2);
  } finally { clock.mockRestore(); }
});

it('shares one speculative budget across renders and handles changed sources without stale binds', () => {
  const { queue, renderer } = setup();
  const a = image(), b = image();
  queue.offer(a); queue.offer(a); queue.offer(b);
  queue.drain(renderer, false, 0.1);
  expect(queue.deferred).toBe(1);
  queue.drain(renderer, false, 1.5);
  expect(renderer.bindTexture).not.toHaveBeenCalled();
  a._image.nativeImg = {}; queue.offer(a);
  queue.beginFrame(); queue.drain(renderer, false, 1.5); queue.drain(renderer, false, 1.5);
  expect(renderer.bindTexture).toHaveBeenCalledOnce();
  expect(renderer.bindTexture).toHaveBeenCalledWith(a.__baseTexture);
  b._image.width = 4096;
  queue.beginFrame(); queue.drain(renderer, false, 1.5);
  expect(queue.size).toBe(0);
  expect(queue.warmed).toBe(1);
});
