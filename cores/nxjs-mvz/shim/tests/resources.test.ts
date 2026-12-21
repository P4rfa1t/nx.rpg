import { describe, it, expect, vi } from 'vitest';
import { installResources } from '../src/resources';

describe('MV scene resource ownership', () => {
  it('keeps cache-only bitmaps pending and promotes a displayed bitmap once', () => {
    const requests: string[] = [];
    class Bitmap {
      static request() {}
      _loadingState = 'none';
      _decodeAfterRequest = true;
      _url = '';
      _requestImage(url: string) { requests.push(url); this._loadingState = 'requesting'; }
      isReady() { return this._loadingState === 'loaded'; }
      isRequestOnly() { return !this._decodeAfterRequest || this.isReady(); }
      addLoadListener() { this.isReady(); }
      decode() { this._decodeAfterRequest = true; this._requestImage(this._url); }
    }
    const manager = { loadSystem(url: string) {
      const b = new Bitmap(); b._requestImage(url); b.addLoadListener(); return b;
    } };
    class Menu {
      create() {
        const hidden = manager.loadSystem('later');
        manager.loadSystem('visible').addLoadListener();
        return hidden;
      }
    }
    const stats = installResources({ Bitmap, ImageManager: manager, Scene_Menu: Menu }, true);
    const hidden = new Menu().create();
    expect(hidden.isRequestOnly()).toBe(true);
    expect(requests).toEqual(['visible']);
    hidden.addLoadListener(); hidden.addLoadListener();
    manager.loadSystem('map');
    expect(requests).toEqual(['visible', 'later', 'map']);
    expect(stats.demanded).toBe(2);
  });

  it('refreshes a transparent scroll background only once when revealed', () => {
    class Base { _refreshBack = undefined as any; }
    const paint = vi.fn();
    Base.prototype._refreshBack = paint;
    class Scroll extends Base { updateTransform() {} }
    const g = { Window: Base, Window_ScrollText: Scroll };
    installResources(g, true);
    const w = Object.assign(Object.create(Scroll.prototype), { visible: true, opacity: 0, backOpacity: 192 });
    w._refreshBack(); w._refreshBack(); w.updateTransform();
    expect(paint).not.toHaveBeenCalled();
    w.opacity = 255; w.updateTransform(); w.updateTransform();
    expect(paint).toHaveBeenCalledOnce();
  });

  it.each(['retry', 'stop', 'replace', 'me', 'failed'])('limits BGM recovery on %s', async mode => {
    const decodeAudioData = vi.fn().mockImplementation(() => Promise.reject({ name: 'EncodingError' }));
    class Sound {
      static _context = { decodeAudioData };
      _autoPlay = true;
      _url = 'track';
      _load(_url: string) {}
      _sourceNode: any;
      _hasError = false;
      _onXhrLoad() { Sound._context.decodeAudioData({}, () => {}); }
    }
    const owner = new Sound();
    vi.spyOn(owner, '_load');
    const am = { _bgmBuffer: owner, _currentBgm: {}, _meBuffer: false };
    const stats = installResources({ WebAudio: Sound, AudioManager: am }, true);
    owner._onXhrLoad();
    if (mode === 'stop') owner._autoPlay = false;
    if (mode === 'replace') am._bgmBuffer = new Sound();
    if (mode === 'me') am._meBuffer = true;
    await Promise.resolve();
    expect(stats.failed).toBe(1);
    expect(Sound._context.decodeAudioData).toBe(decodeAudioData);
    if (mode !== 'retry' && mode !== 'failed') return expect(owner._load).not.toHaveBeenCalled();
    expect(owner._load).toHaveBeenCalledWith('track');
    if (mode === 'retry') {
      decodeAudioData.mockResolvedValueOnce({});
      owner._sourceNode = {};
    }
    owner._onXhrLoad(); await Promise.resolve();
    expect(owner._load).toHaveBeenCalledOnce();
    expect(stats.recovered).toBe(mode === 'retry' ? 1 : 0);
    expect(owner._hasError).toBe(mode === 'failed');
  });
});

it.each([true, false])('tracks first and repeat menu starts without requiring an MV cache (%s)', mv => {
  class Menu { create() {} start() {} }
  const stats = installResources({ Scene_Menu: Menu }, mv);
  vi.useFakeTimers();
  try {
    for (const delay of [100, 30, 40]) {
      const menu = new Menu(); menu.create(); vi.advanceTimersByTime(delay); menu.start(); menu.start();
    }
    expect([stats.menuCount, stats.menuFirst, stats.menuMax, stats.menuRepeatTotal, stats.menuMs]).toEqual([3,100,100,70,40]);
  } finally { vi.useRealTimers(); }
});
