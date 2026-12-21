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
  onFrame?: (time: number) => void;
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
    const prevKeys = new Map<string, number>();
    const dispatchKey = (type: 'keydown' | 'keyup', key: string, keyCode: number) => {
      if (typeof g.document?.dispatchEvent === 'function') {
        g.document.dispatchEvent({ type, key, keyCode, which: keyCode, preventDefault: () => {} });
      }
      if (typeof g.dispatchEvent === 'function') {
        g.dispatchEvent({ type, key, keyCode, which: keyCode, preventDefault: () => {} });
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
    // Two-finger touch tap -> RPG Maker cancel (Escape / right-click)
    const scr = g.screen;
    if (manifest.runtime.enableTouch && scr && typeof scr.addEventListener === 'function') {
      let twoFingerStart = 0;
      scr.addEventListener('touchstart', (ev: any) => {
        if (ev?.touches?.length === 2) {
          twoFingerStart = Date.now();
        }
      });
      scr.addEventListener('touchend', (ev: any) => {
        if (twoFingerStart > 0 && Date.now() - twoFingerStart < 450 && (ev?.touches?.length ?? 0) === 0) {
          twoFingerStart = 0;
          dispatchKey('keydown', 'Escape', 27);
          setTimeout(() => dispatchKey('keyup', 'Escape', 27), 50);
        }
      });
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
      if (buttons && isExitComboPressed(buttons, exitCombo)) {
        this.dispose();
        onExitRequested();
        return;
      }

      const axes = pad?.axes;
      const axX = axes?.[0] ?? 0;
      const axY = axes?.[1] ?? 0;

      syncKey(pressed(14) || axX < -0.45, 'ArrowLeft', 37);
      syncKey(pressed(12) || axY < -0.45, 'ArrowUp', 38);
      syncKey(pressed(15) || axX > 0.45, 'ArrowRight', 39);
      syncKey(pressed(13) || axY > 0.45, 'ArrowDown', 40);

      const editWin = g.SceneManager?._scene?._editWindow;
      const useSwkbd = manifest.runtime.enableSoftwareKeyboard &&
        typeof editWin?.name === 'function' && typeof editWin.maxLength === 'function';
      const menuHeld = btn(menuButton);
      syncKey(btn(confirmButton), 'Enter', 13);
      // Stock MV/MZ treats Escape as both menu and cancel. Merge the sources
      // so releasing one button doesn't cancel the other button's held state.
      syncKey(btn(cancelButton) || (menuHeld && !useSwkbd), 'Escape', 27);
      syncKey(btn(auxiliaryButton), 'Shift', 16);
      syncKey(btn(pageUpButton), 'PageUp', 33);
      syncKey(btn(pageDownButton), 'PageDown', 34);
      syncKey(hasControlShortcut && btn('ZL'), 'Control', 17);
      for (const [value, sources] of shortcuts) {
        syncKey(sources.some(btn), value === 'Tab' ? value : value.toLowerCase(),
          value === 'Tab' ? 9 : value.charCodeAt(0));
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
    this.releaseKeys?.();
    this.releaseKeys = undefined;
    globalThis.removeEventListener?.('beforeunload', this.preventRuntimeExit);
  }

  async openSoftwareKeyboard(initialText: string, maxLength: number): Promise<string | null> {
    const g = globalThis as any;
    const kbd = g.navigator?.virtualKeyboard;
    if (!kbd || typeof kbd.show !== 'function') {
      return initialText;
    }
    const clampedMax = Math.max(1, maxLength);
    return new Promise((resolve) => {
      let settled = false;
      let shown = false;
      const cleanup = () => {
        kbd.removeEventListener?.('submit', onSubmit);
        kbd.removeEventListener?.('geometrychange', onGeometryChange);
      };
      const finish = (val: string | null) => {
        if (settled) return;
        settled = true;
        cleanup();
        resolve(val === null ? null : val.slice(0, clampedMax));
      };
      const onSubmit = () => {
        finish(String(kbd.value ?? ''));
      };
      const onGeometryChange = () => {
        const w = kbd.boundingRect?.width ?? 0;
        if (w > 0) {
          shown = true;
        } else if (shown) {
          finish(null);
        }
      };
      try {
        kbd.maxLength = clampedMax;
        kbd.value = initialText.slice(0, clampedMax);
        kbd.addEventListener?.('submit', onSubmit);
        kbd.addEventListener?.('geometrychange', onGeometryChange);
        kbd.show();
      } catch {
        finish(initialText);
      }
    });
  }
}
