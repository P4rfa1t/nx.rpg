// Keep nx.js Event/UIEvent/TouchEvent when available. Pixi v4 uses instanceof
// checks and writes pointer metadata onto the event and changed touches.
export function installInputEvents(g: any, touch: boolean) {
  g.Event ??= Event;
  g.UIEvent ??= class UIEvent extends g.Event {
    view: any;
    detail: number;
    constructor(type: string, init: any = {}) {
      super(type, init);
      this.view = init.view ?? null;
      this.detail = init.detail ?? 0;
    }
  };
  g.MouseEvent ??= class MouseEvent extends g.UIEvent {
    constructor(type: string, init: any = {}) {
      super(type, init);
      for (const k of ['button','buttons','clientX','clientY','screenX','screenY','movementX','movementY']) {
        (this as any)[k] = init[k] ?? 0;
      }
      for (const k of ['altKey','ctrlKey','metaKey','shiftKey']) (this as any)[k] = !!init[k];
      this.pageX = init.pageX ?? init.clientX ?? 0;
      this.pageY = init.pageY ?? init.clientY ?? 0;
      this.relatedTarget = init.relatedTarget ?? null;
    }
    pageX: number;
    pageY: number;
    relatedTarget: any;
  };
  g.TouchEvent ??= class TouchEvent extends g.UIEvent {
    constructor(type: string, init: any = {}) {
      super(type, init);
      for (const k of ['touches','targetTouches','changedTouches']) {
        const list = Array.from(init[k] ?? []);
        Object.defineProperty(list, 'item', { value: (i: number) => list[i] ?? null });
        (this as any)[k] = list;
      }
    }
  };
  if (touch && !('ontouchstart' in g)) g.ontouchstart = null;
}

export const pointerType = /^(?:mouse(?:down|up|move|over|out)|click|touch(?:start|move|end|cancel))$/;

export function sendPointer(g: any, type: string, data: any, canvas = g.Graphics?._canvas) {
  const target = canvas?.dispatchEvent ? canvas : g.document;
  if (!target?.dispatchEvent) return;
  const Constructor = type.startsWith('touch') ? g.TouchEvent : g.MouseEvent;
  const init = { bubbles: true, cancelable: true, view: g, ...data };
  const event = Constructor ? new Constructor(type, init) : { type, ...init, preventDefault() {}, stopPropagation() {} };
  // Browser MouseEvent derives pageX/Y from clientX/Y. MV expects CSS page
  // coordinates while Pixi expects physical coordinates relative to the view.
  for (const key of ['pageX', 'pageY']) if (key in data && event[key] !== data[key]) {
    Object.defineProperty(event, key, { value: data[key], configurable: true });
  }
  target.dispatchEvent(event);
}
