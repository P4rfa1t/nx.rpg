import { expect, it, vi } from 'vitest';
import { PerformanceControllerImpl } from '../src/perf';

function setup() {
  const raster = vi.fn(), draw = vi.fn(), refresh = vi.fn();
  class Sprite {
    pluginName = 'sprite'; _isPicture = true; blendMode = 0;
    _bitmap = { isReady: () => true, baseTexture: { premultipliedAlpha: true } };
    _blendColor = [0, 0, 0, 0]; _colorTone = [0, 0, 0, 0];
    setColorTone(t: number[]) { this._colorTone = [...t]; this._refresh(); }
    _needsTint() { return this._colorTone.some(Boolean); }
    _createTinter() {}
    _executeTint() { raster(this._colorTone); }
    _refresh() { refresh(); if (this._needsTint()) this._executeTint(); }
    _renderCanvas() { return 'canvas'; }
    _renderWebGL(renderer: any) { return renderer.plugins.picture._renderNormal(this, 'default'); }
  }
  class Picture extends Sprite {}
  class PictureShader { uniforms = { uTone: new Float32Array(3) }; }
  const scene = { updateScene(t: number[]) { picture.setColorTone(t); return t[0]; } };
  const perf = new PerformanceControllerImpl();
  const picture = new Picture();
  const plugin = { normalShader: [{}], _renderNormal: draw };
  const renderer = { gl: {}, bindVao: vi.fn(), bindShader: vi.fn(), plugins: { picture: plugin } };
  perf.observeScene(scene, { Sprite, Sprite_Picture: Picture, PIXI: { extras: { PictureShader } },
    Graphics: { canUseDifferenceBlend: () => true } });
  return { picture, scene, renderer, raster, draw, refresh, perf };
}

it('runs every tick but draws one final GPU tone, restoring the renderer even on exceptions', () => {
  const { picture, scene, renderer, raster, draw, perf } = setup();
  for (let tick = 1; tick <= 14; tick++) {
    expect(scene.updateScene([-tick, 22.5, 0, 0])).toBe(-tick);
    expect(picture._colorTone[0]).toBe(-tick);
  }
  picture._renderWebGL(renderer);
  expect(draw).toHaveBeenCalledOnce();
  const tone = draw.mock.calls[0][1].uniforms.uTone;
  expect(tone[0]).toBeCloseTo(-14 / 255);
  expect(tone[1]).toBeCloseTo(23 / 255);
  expect(perf.pictures.merged).toBe(13);
  expect(perf.pictures.gpu).toBe(1);
  expect(raster).not.toHaveBeenCalled();
  draw.mockImplementationOnce(() => { throw new Error('draw'); });
  expect(() => picture._renderWebGL(renderer)).toThrow('draw');
  expect(renderer.plugins.picture._renderNormal).toBe(draw);
  picture._renderCanvas();
  expect(raster).toHaveBeenCalledOnce();
});

it('materializes intermediate snapshots, falls back for grayscale and respects immediate refreshes', () => {
  const { picture, scene, renderer, raster, draw } = setup();
  scene.updateScene([1, 0, 0, 1]);
  picture._renderCanvas();
  scene.updateScene([2, 0, 0, 2]);
  scene.updateScene([3, 0, 0, 3]);
  picture._renderWebGL(renderer);
  expect(draw).toHaveBeenCalledWith(picture, 'default');
  scene.updateScene([4, 0, 0, 0]);
  picture._refresh();
  picture._renderWebGL(renderer);
  picture.setColorTone([5, 0, 0, 0]);
  expect(raster.mock.calls.map(args => args[0][0])).toEqual([1, 3, 4, 5]);
});
