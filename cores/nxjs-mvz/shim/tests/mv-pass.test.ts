import { expect, it, vi } from 'vitest';
import { MvPass } from '../src/perf/mv';

function scene() {
  const calls: string[] = [];
  return {
    calls, _currentTime: 0, _deltaTime: 1 / 60, _accumulator: 0,
    _getTimeInMsWithoutMobileSafari: () => 150,
    updateInputData: () => calls.push('input'), changeScene: () => calls.push('change'),
    updateScene: () => calls.push('update'), renderScene: () => calls.push('draw'),
    requestUpdate: () => calls.push('next'),
  };
}

it('spreads nine steps over six renders without reordering input or scene changes', () => {
  const m = scene(), pass = new MvPass();
  const clock = vi.spyOn(performance, 'now').mockReturnValue(1);
  try {
    for (let i = 0; i < 6; i++) pass.runFrame(m);
    expect(m.calls.join(' ')).toBe(('input change update '.repeat(2) + 'draw next input change update draw next ').repeat(3).trim());
    expect([pass.maxTicks, pass.paced, pass.queued]).toEqual([2, 5, 0]);
  } finally { clock.mockRestore(); }
});

it('yields after a costly first step and bounds sustained overload', () => {
  const m = scene(), pass = new MvPass();
  let time = 0;
  const clock = vi.spyOn(performance, 'now').mockImplementation(() => time += 11);
  m._getTimeInMsWithoutMobileSafari = () => m._currentTime + 400;
  try {
    for (let i = 0; i < 100; i++) pass.runFrame(m);
    expect(pass.maxTicks).toBe(1);
    expect(m._accumulator).toBeLessThanOrEqual(0.25);
    expect(m.calls.filter(k => k === 'update')).toHaveLength(100);
  } finally { clock.mockRestore(); }
});

it('preserves custom plugin loops', () => {
  const updateMain = vi.fn(), manager = { updateMain };
  new MvPass().install({ SceneManager: manager });
  expect(manager.updateMain).toBe(updateMain);
});

it('keeps prescribed skips but suppresses speculative skips in stock MV', () => {
  const graphics: any = { _skipCount: 0, frameCount: 0, _maxSkip: 3, _renderer: { render: vi.fn() },
    render: function(this: any, stage: any) {
      if (this._skipCount <= 0) {
        var startTime = Date.now();
        if (stage) {
          this._renderer.render(stage);
          if (this._renderer.gl && this._renderer.gl.flush) { this._renderer.gl.flush(); }
        }
        var endTime = Date.now();
        var elapsed = endTime - startTime;
        this._skipCount = Math.min(Math.floor(elapsed / 15), this._maxSkip);
        this._rendered = true;
      } else { this._skipCount--; this._rendered = false; }
      this.frameCount++;
    } };
  const pass = new MvPass();
  pass.install({ Graphics: graphics });
  const now = vi.spyOn(Date, 'now').mockReturnValueOnce(1).mockReturnValueOnce(33);
  try {
    graphics.render({});
    expect(graphics._skipCount).toBe(0);
    graphics._skipCount = 1; graphics.render({});
    expect([pass.prevented, pass.skipped]).toEqual([2, 1]);
    expect(graphics._renderer.render).toHaveBeenCalledOnce();
  } finally { now.mockRestore(); }
});
