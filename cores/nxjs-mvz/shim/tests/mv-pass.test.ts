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

it('spreads nine steps over three renders without reordering input or scene changes', () => {
  const m = scene(), pass = new MvPass();
  const clock = vi.spyOn(performance, 'now').mockReturnValue(1);
  try {
    for (let i = 0; i < 3; i++) pass.runFrame(m);
    expect(m.calls.join(' ')).toBe(('input change update '.repeat(3) + 'draw next ').repeat(3).trim());
    expect([pass.maxTicks, pass.paced, pass.queued]).toEqual([3, 2, 0]);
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
