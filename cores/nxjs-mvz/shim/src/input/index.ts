import { StoryMonitor } from '../story';
import { clipText, type FormBridge } from '../dom/forms';
import { bridgeTouches, pictureMenu } from './pointer';
import type { ControllerButton, LaunchManifest } from '../types';

/**
 * Bridges Switch Joy-Con / Pro Controller (`navigator.getGamepads()`), Handheld
 * Touchscreen (`screen` touch events), and Horizon Software Keyboard (`Switch.keyboard` / `swkbd`)
 * into RPG Maker MV/MZ `Input` and `TouchInput` events.
 * Also polls `manifest.input.exitCombo` every frame to trigger clean return to Launcher.
 */
export interface SwitchInputBridge {
  install(manifest: LaunchManifest, onExitRequested: () => void): void;
  openSoftwareKeyboard(initialText: string, maxLength: number): Promise<string | null>;
}

// nx.js exposes standard Web Gamepad indices, independent of Switch HID bit order.
const BUTTON_NAME_TO_GAMEPAD_INDEX: Readonly<Record<ControllerButton, number>> = {
  B: 0,
  A: 1,
  Y: 2,
  X: 3,
  L: 4,
  R: 5,
  ZL: 6,
  ZR: 7,
  MINUS: 8,
  PLUS: 9,
  LSTICK: 10,
  RSTICK: 11,
};
const DEFAULT_EXIT_COMBO = ['L', 'R', 'PLUS'] as const;

function isControllerButton(button: unknown): button is ControllerButton {
  return typeof button === 'string' && Object.hasOwn(BUTTON_NAME_TO_GAMEPAD_INDEX, button);
}

function readBinding(button: unknown, fallback: ControllerButton): ControllerButton {
  return isControllerButton(button) ? button : fallback;
}

function readExitCombo(value: unknown): readonly ControllerButton[] {
  if (Array.isArray(value) && value.every(isControllerButton)) {
    const buttons = [...new Set(value)];
    if (buttons.length >= 2) return buttons;
  }
  return DEFAULT_EXIT_COMBO;
}

export function isExitComboPressed(
  pressedButtons: ReadonlyArray<{ pressed?: boolean } | undefined>,
  exitCombo: readonly string[],
): boolean {
  const first = exitCombo[0];
  let distinct = false;
  for (const name of exitCombo) {
    if (!isControllerButton(name) || !pressedButtons[BUTTON_NAME_TO_GAMEPAD_INDEX[name]]?.pressed) {
      return false;
    }
    if (name !== first) distinct = true;
  }
  return distinct;
}

export class SwitchInputBridgeImpl implements SwitchInputBridge {
  forms?: FormBridge;
  private keyboardBusy = false;
  private keyboardReports = 12;
  private guardKeys = false;
  onFrame?: (time: number) => void;
  private restoreDash?: () => void;
  onDiagnostic?: (line: string) => void;
  private releasePointer?: () => void;
  private detachTouch?: () => void;
  private releaseKeys?: () => void;
  private frameId: number | null = null;
  private readonly preventRuntimeExit = (event: Event) => event.preventDefault();

  blockNativePlusExit(): void {
    // nx.js dispatches beforeunload on Plus before running animation callbacks.
    globalThis.addEventListener?.('beforeunload', this.preventRuntimeExit);
  }

  install(manifest: LaunchManifest, onExitRequested: () => void): void {
    const g = globalThis as any;
    this.blockNativePlusExit();
    const swapAB = manifest.input.swapConfirmCancel;
    const confirmButton = swapAB ? 'B' : 'A';
    const cancelButton = swapAB ? 'A' : 'B';
    const menuButton = readBinding(manifest.input.menu, 'X');
    const pageUpButton = readBinding(manifest.input.pageUp, 'L');
    const pageDownButton = readBinding(manifest.input.pageDown, 'R');
    const auxiliaryButton = readBinding(manifest.input.auxiliary, 'Y');
    const exitCombo = readExitCombo(manifest.input.exitCombo);
    // An explicit action on ZL replaces its legacy secondary Control binding.
    const hasControlShortcut = ![menuButton, pageUpButton, pageDownButton, auxiliaryButton].includes('ZL');
    let menuWasHeld = false;
    let stickActive = false, stickRun = false;
    const player = g.Game_Player?.prototype;
    const dash = player?.isDashButtonPressed;
    // Do not synthesize Shift: it also controls text, menus and plugin hotkeys.
    // Preserve custom dash logic, forced routes, vehicles and map restrictions.
    const standard = typeof dash === 'function' && Function.prototype.toString.call(dash)
      .replace(/\s/g, '').replace(/"/g, "'").replace('constshift=', 'varshift=') ===
      "function(){varshift=Input.isPressed('shift');if(ConfigManager.alwaysDash){return!shift;}else{returnshift;}}";
    const analog = manifest.input.analogDash === true && standard &&
      Object.getOwnPropertyDescriptor(player, 'isDashButtonPressed')?.writable;
    if (analog) {
      const selectDash = function (this: any) {
        if (!stickActive || this !== g.$gamePlayer || g.Input?.isPressed?.('shift')) return dash.apply(this, arguments);
        return stickRun;
      };
      player.isDashButtonPressed = selectDash;
      this.restoreDash = () => { if (player.isDashButtonPressed === selectDash) player.isDashButtonPressed = dash; };
    }

    // The bridge emits keyboard events for gameplay. Polling the same raw pad
    // inside RPG Maker would apply a second, sometimes contradictory mapping.
    if (typeof g.Input?._pollGamepads === 'function') {
      g.Input._pollGamepads = () => {};
    }

    const reserved = new Set([confirmButton, cancelButton, menuButton, pageUpButton, pageDownButton,
      auxiliaryButton, 'ZL', ...exitCombo]);
    const shortcuts = new Map<string, ControllerButton[]>();
    for (const [button, value] of Object.entries(manifest.input.keyboard ?? {})) {
      if (!isControllerButton(button) || reserved.has(button) || typeof value !== 'string' ||
          !/^(?:[A-Z0-9]|Tab)$/.test(value)) continue;
      const sources = shortcuts.get(value) ?? [];
      sources.push(button);
      shortcuts.set(value, sources);
    }
    const bindings = Array.from(shortcuts, ([value, sources]) => ({
      sources, key: value === 'Tab' ? value : value.toLowerCase(), code: value === 'Tab' ? 9 : value.charCodeAt(0),
    }));
    const prevKeys = new Map<string, number>();
    const preventDefault = () => {};
    const dispatchKey = (type: 'keydown' | 'keyup', key: string, keyCode: number) => {
      if (typeof g.document?.dispatchEvent === 'function') {
        g.document.dispatchEvent({ type, key, keyCode, which: keyCode, preventDefault });
      }
      if (typeof g.dispatchEvent === 'function') {
        g.dispatchEvent({ type, key, keyCode, which: keyCode, preventDefault });
      }
    };

    const syncKey = (active: boolean, key: string, keyCode: number) => {
      const wasActive = prevKeys.has(key);
      if (active && !wasActive) {
        prevKeys.set(key, keyCode);
        dispatchKey('keydown', key, keyCode);
      } else if (!active && wasActive) {
        prevKeys.delete(key);
        dispatchKey('keyup', key, keyCode);
      }
    };

    this.releaseKeys = () => {
      for (const [key, code] of prevKeys) dispatchKey('keyup', key, code);
      prevKeys.clear();
    };
    // Bound SD writes per session. Never log keyboard text or raw device IDs.
    const counts = new Map<string, number>();
    const trace = (line: string) => {
      if (!this.onDiagnostic) return;
      const kind = line.split(' ', 1)[0];
      const n = counts.get(kind) ?? 0;
      if (n >= 6) return;
      counts.set(kind, n + 1);
      try { this.onDiagnostic(`[INPUT] ${line}`); } catch { /* diagnostics only */ }
    };
    const story = new StoryMonitor(g, this.onDiagnostic);
    const menuPointer = pictureMenu(g, trace);
    const temp = g.Game_Temp?.prototype;
    const original = temp?.onTouchPicture;
    const observed = function (this: any, param: unknown, id: number) {
      const result = original.apply(this, arguments);
      trace(`pictureHit id=${id} accepted=${this._touchPictureParam === param && this._touchPictureId === id}`);
      return result;
    };
    if (typeof original === 'function' && Object.getOwnPropertyDescriptor(temp, 'onTouchPicture')?.writable) {
      temp.onTouchPicture = observed;
    }
    this.releasePointer = () => {
      story.preview(false);
      if (temp?.onTouchPicture === observed) temp.onTouchPicture = original;
      menuPointer(0, false, true);
    };
    let connected: boolean | undefined;
    if (manifest.runtime.enableTouch && g.screen?.addEventListener) {
      this.detachTouch = bridgeTouches(g, () => {
        dispatchKey('keydown', 'Escape', 27);
        setTimeout(() => dispatchKey('keyup', 'Escape', 27), 50);
      }, trace, (x, y) => !!this.forms?.touch(x, y));
    }

    // Allocate helpers once per installation, not once per animation frame.
    let buttons: Gamepad['buttons'] | undefined;
    const pressed = (index: number) => Boolean(buttons?.[index]?.pressed);
    const btn = (name: ControllerButton) => pressed(BUTTON_NAME_TO_GAMEPAD_INDEX[name]);
    const pollFrame = (time: number) => {
      if (this.frameId === null) return;
      this.onFrame?.(time);
      // install() runs before game startup. Keep input ahead of game updates
      // by queuing the next poll before dispatching this frame's key events.
      this.frameId = g.requestAnimationFrame(pollFrame);
      const pads = g.navigator?.getGamepads?.();
      let pad: Gamepad | undefined;
      for (let i = 0; pads && i < pads.length; i++) {
        if (pads[i]?.connected) { pad = pads[i]; break; }
      }
      buttons = pad?.buttons;
      if (connected !== !!pad) {
        connected = !!pad;
        trace(`pad connected=${connected} buttons=${buttons?.length ?? 0} axes=${pad?.axes?.length ?? 0} touch=${manifest.runtime.enableTouch}`);
      }
      if (buttons && isExitComboPressed(buttons, exitCombo)) {
        this.dispose();
        onExitRequested();
        return;
      }

      story.sample(time, !!this.forms?.active);
      story.preview(!this.forms?.active && btn('PLUS') && !btn('L') && !btn('R') && !manifest.input.keyboard?.PLUS);
      if (this.forms?.poll(btn(confirmButton), btn(cancelButton), btn('X')) || this.keyboardBusy) {
        this.guardKeys = true;
        this.releaseKeys?.();
        return;
      }
      if (this.guardKeys) {
        if (btn(confirmButton) || btn(cancelButton) || btn('X') || btn(menuButton)) return;
        this.guardKeys = false;
      }
      const axes = pad?.axes;
      const axX = axes?.[0] ?? 0;
      const axY = axes?.[1] ?? 0;

      const deadzone = analog ? 0.3 : 0.45;
      if (analog) {
        stickActive = !(pressed(12) || pressed(13) || pressed(14) || pressed(15)) &&
          Math.max(Math.abs(axX), Math.abs(axY)) > deadzone;
        stickRun = stickActive && axX * axX + axY * axY >= (stickRun ? 0.49 : 0.64);
      }
      const up = pressed(12) || axY < -deadzone, down = pressed(13) || axY > deadzone;
      let pointing = false;
      try { pointing = menuPointer(Number(down) - Number(up), btn(confirmButton)); }
      catch (error) { trace(`menuError ${String(error).slice(0, 160)}`); }
      syncKey(pressed(14) || axX < -deadzone, 'ArrowLeft', 37);
      syncKey(!pointing && up, 'ArrowUp', 38);
      syncKey(pressed(15) || axX > deadzone, 'ArrowRight', 39);
      syncKey(!pointing && down, 'ArrowDown', 40);

      const editWin = g.SceneManager?._scene?._editWindow;
      const useSwkbd = manifest.runtime.enableSoftwareKeyboard &&
        typeof editWin?.name === 'function' && typeof editWin.maxLength === 'function';
      const menuHeld = btn(menuButton);
      syncKey(!pointing && btn(confirmButton), 'Enter', 13);
      // Stock MV/MZ treats Escape as both menu and cancel. Merge the sources
      // so releasing one button doesn't cancel the other button's held state.
      syncKey(btn(cancelButton) || (menuHeld && !useSwkbd), 'Escape', 27);
      syncKey(btn(auxiliaryButton), 'Shift', 16);
      syncKey(btn(pageUpButton), 'PageUp', 33);
      syncKey(btn(pageDownButton), 'PageDown', 34);
      syncKey(hasControlShortcut && btn('ZL'), 'Control', 17);
      for (let i = 0; i < bindings.length; i++) {
        const binding = bindings[i];
        syncKey(binding.sources.some(btn), binding.key, binding.code);
      }

      if (menuHeld && !menuWasHeld && useSwkbd) {
        const initial = String(editWin.name() ?? '');
        const maxLen = Number(editWin.maxLength() ?? 12);
        void this.openSoftwareKeyboard(initial, maxLen).then((entered) => {
          if (entered !== null && entered.length > 0 && typeof editWin._name !== 'undefined') {
            editWin._name = entered.slice(0, maxLen);
            editWin._index = editWin._name.length;
            editWin.refresh?.();
          }
        });
      }
      menuWasHeld = menuHeld;
    };
    this.frameId = g.requestAnimationFrame(pollFrame);
  }

  dispose(): void {
    if (this.frameId !== null) {
      cancelAnimationFrame(this.frameId);
      this.frameId = null;
    }
    this.releasePointer?.();
    this.releasePointer = undefined;
    this.detachTouch?.();
    this.detachTouch = undefined;
    this.restoreDash?.();
    this.restoreDash = undefined;
    this.releaseKeys?.();
    this.releaseKeys = undefined;
    this.forms?.clear();
    globalThis.removeEventListener?.('beforeunload', this.preventRuntimeExit);
  }

  async openSoftwareKeyboard(initialText: string, maxLength: number, mode = 0): Promise<string | null> {
    if (this.keyboardBusy || !(maxLength > 0)) return null;
    const g = globalThis as any;
    const max = Math.min(500, Math.floor(maxLength));
    const initial = clipText(initialText, max);
    this.keyboardBusy = true;
    try {
      // Accessing navigator.virtualKeyboard allocates an inline keyboard.
      let text: unknown;
      try { text = g.Switch?.nxrpgForm?.(initial, max, mode); }
      catch { /* Creation failed. Try the inline provider if safe. */ }
      if (text !== undefined) {
        // MV accumulates elapsed wall time between frames. Do not replay time
        // spent in the blocking system applet as extra game updates.
        const manager = g.SceneManager;
        if (typeof manager?._getTimeInMsWithoutMobileSafari === 'function' && Number.isFinite(manager._currentTime)) {
          manager._currentTime = manager._getTimeInMsWithoutMobileSafari();
        }
        if (this.keyboardReports-- > 0) this.onDiagnostic?.(`[FORM] keyboard=system accepted=${typeof text === 'string'}`);
        return typeof text === 'string' ? clipText(text, max) : null;
      }
      if (mode === 2) return null; // Never expose a password in an unmasked fallback.
      const kbd = g.navigator?.virtualKeyboard;
      if (!kbd?.show) return null;
      kbd.type = mode === 1 ? 1 : 8;
      const result = await this.inlineKeyboard(kbd, initial, max);
      if (this.keyboardReports-- > 0) this.onDiagnostic?.(`[FORM] keyboard=inline accepted=${result !== null}`);
      return result;
    } catch { return null; }
    finally { this.keyboardBusy = false; this.guardKeys = true; }
  }

  private inlineKeyboard(kbd: any, initialText: string, clampedMax: number): Promise<string | null> {
    return new Promise((resolve) => {
      let settled = false;
      let shown = false;
      let timer: ReturnType<typeof setTimeout> | undefined;
      const cleanup = () => {
        if (timer !== undefined) clearTimeout(timer);
        kbd.removeEventListener?.('submit', onSubmit);
        kbd.removeEventListener?.('geometrychange', onGeometryChange);
      };
      const finish = (val: string | null) => {
        if (settled) return;
        settled = true;
        cleanup();
        resolve(val === null ? null : clipText(val, clampedMax));
      };
      const onSubmit = () => {
        finish(String(kbd.value ?? ''));
      };
      const onGeometryChange = () => {
        const w = kbd.boundingRect?.width ?? 0;
        if (w > 0) {
          shown = true;
        } else if (shown && timer === undefined) {
          timer = setTimeout(() => finish(null), 0);
        }
      };
      try {
        kbd.maxLength = clampedMax;
        kbd.value = initialText.slice(0, clampedMax);
        kbd.addEventListener?.('submit', onSubmit);
        kbd.addEventListener?.('geometrychange', onGeometryChange);
        kbd.show();
      } catch {
        finish(null);
      }
    });
  }
}
