export function clipText(text: string, max: number) {
  return text.slice(0, max).replace(/[\uD800-\uDBFF]$/, '');
}

function emit(node: any, type: string, props = {}) {
  const event = Object.assign(new Event(type, { cancelable: true }), props);
  // nx.js Event.stopPropagation is a no-op without a DOM tree.
  let stopped = false;
  const stop = event.stopPropagation.bind(event);
  event.stopPropagation = () => { stopped = true; stop(); };
  const allowed = node.dispatchEvent(event);
  return allowed && !stopped && !event.defaultPrevented && !event.cancelBubble;
}

function usable(node: any) {
  return !node.disabled && !node.hidden && node.style?.display !== 'none' && node.style?.visibility !== 'hidden';
}

export function formOf(node: any) {
  for (let p = node.parentNode; p; p = p.parentNode) if (p.tagName === 'FORM') return p;
}

export function clickControl(node: any) {
  if (!usable(node)) return;
  const form = formOf(node);
  if (emit(node, 'click') && node.type === 'submit' && form && form.contains(node)) form.requestSubmit(node);
}

// Plugins often use siblings without an actual FORM. Never search outside
// the immediate container for those buttons or the optional length counter.
function controls(field: any) {
  const form = formOf(field);
  const nodes: any[] = form ? Array.from(form.getElementsByTagName('*')) : field.parentNode?.children ?? [];
  const buttons = nodes.filter(n => usable(n) && (n.tagName === 'BUTTON' ||
    (n.tagName === 'INPUT' && /^(button|submit|reset)$/.test(n.type))));
  const cancel = buttons.find(n => /^(cancel|back|取消|返回|キャンセル)$/i.test((n.value || n.textContent).trim()));
  const submit = buttons.find(n => n !== cancel && n.type === 'submit') ??
    buttons.find(n => n !== cancel && /^(ok|confirm|确定|確認|決定)$/i.test((n.value || n.textContent).trim()));
  let limit = field.maxLength;
  if (limit < 0 && nodes.filter(n => n.tagName === 'INPUT' && n.type === 'text').length === 1) {
    const counter = nodes.find(n => n.tagName === 'SPAN' && /^\d+\s*\/\s*\d+$/.test(n.textContent));
    if (counter && Number(counter.textContent.split('/')[0]) === field.value.length) limit = Number(counter.textContent.split('/')[1]);
  }
  return { form, submit, cancel, max: limit < 0 ? 500 : Math.min(limit, 500) };
}

export class FormBridge {
  private field: any;
  private scene: any;
  private panel: any;
  private busy = false;
  private held = true;
  private generation = 0;
  private budget = 24;
  constructor(private g: any, private open: (text: string, max: number, mode: number) => Promise<string | null>,
    private log?: (line: string) => void) {}
  private trace(state: string) {
    if (this.budget-- > 0) this.log?.(`[FORM] ${state}`);
  }
  get active() { return !!this.field; }
  focus(field: any) {
    if (!usable(field) || field.readOnly || !/^(text|password|number|search|tel|email|url)$/.test(field.type)) return;
    if (this.field === field && this.busy) return;
    this.clear();
    this.field = field;
    this.scene = this.g.SceneManager?._scene;
    this.held = true;
    // Let the plugin finish attaching handlers and entering its wait mode.
    const token = this.generation;
    if (!this.busy) setTimeout(() => { if (token === this.generation) void this.edit(); }, 0);
  }
  clear() {
    this.generation++;
    this.field = this.scene = undefined;
    const panel = this.panel;
    this.panel = undefined;
    if (panel) {
      panel.parent?.removeChild(panel);
      panel.bitmap?.destroy?.();
      panel.destroy?.({ texture: false, baseTexture: false });
    }
  }
  private valid() {
    const f = this.field;
    return f && f.ownerDocument?.activeElement === f && f.ownerDocument.body.contains(f) && usable(f) && !f.readOnly &&
      (!this.scene || this.scene === this.g.SceneManager?._scene);
  }
  private async edit() {
    if (!this.valid() || this.busy) return;
    const f = this.field, token = this.generation, {max} = controls(f);
    if (!max) return;
    this.busy = true;
    try {
      this.trace(`open max=${max}`);
      const result = await this.open(String(f.value), max, f.type === 'password' ? 2 : f.type === 'number' || f.inputMode === 'numeric' ? 1 : 0);
      if (token !== this.generation || !this.valid()) return;
      if (result === null) { this.trace('cancel'); return; }
      const value = clipText(result, max);
      if (f.type === 'number' && value && !/^-?\d+(\.\d+)?$/.test(value)) return;
      if (f.value !== value) {
        f.value = value;
        emit(f, 'input');
        if (this.valid() && token === this.generation) emit(f, 'change');
      }
      if (token === this.generation && this.valid() && f.tagName !== 'TEXTAREA') this.enter();
    } catch { this.trace('keyboardError'); }
    finally {
      this.busy = false;
      this.held = true;
      if (token !== this.generation && this.valid()) void this.edit();
    }
  }
  private enter() {
    const f = this.field, token = this.generation;
    const key = {key:'Enter', code:'Enter', keyCode:13, which:13};
    const proceed = emit(f, 'keydown', key);
    if (this.valid() && token === this.generation) {
      const up = emit(f, 'keyup', key);
      if (proceed && up && this.valid() && token === this.generation) {
        const {submit, form} = controls(f);
        if (submit) submit.click();
        else if (form) form.requestSubmit();
        else f.blur();
      }
    }
    this.trace(`enter closed=${!this.active}`);
  }
  poll(a: boolean, b: boolean, x: boolean) {
    if (!this.active) return false;
    if (!this.valid()) { this.clear(); return false; }
    if (!this.busy) {
      try { this.draw(); } catch { this.trace('panelError'); }
      if (!this.held) {
        if (a) void this.edit();
        else if (b) {
          const {cancel, submit, form} = controls(this.field);
          if (cancel) cancel.click();
          else if (!submit && !form && !this.g.Input?.formMode) this.field.blur();
        } else if (x) this.enter();
      }
      this.held = a || b || x;
    }
    return true;
  }
  touch(x: number, y: number) {
    if (!this.active) return false;
    if (!this.busy && this.valid()) {
      const p = this.panel, rect = this.g.Graphics?._canvas?.getBoundingClientRect?.();
      const px = (x - rect?.left) * this.g.Graphics?.width / rect?.width - p?.x;
      const py = (y - rect?.top) * this.g.Graphics?.height / rect?.height - p?.y;
      if (p && px >= 0 && px < p.bitmap.width && py >= 60 && py < 116) {
        if (px < p.bitmap.width / 2) controls(this.field).cancel?.click();
        else this.enter();
      } else void this.edit();
    }
    return true;
  }
  private draw() {
    const {SceneManager, Sprite, Bitmap, Graphics} = this.g;
    const scene = SceneManager?._scene;
    if (!scene?.addChild || !Sprite || !Bitmap) return;
    const width = Math.min(480, Graphics.width - 16);
    if (!this.panel) {
      this.scene = scene;
      const panel = new Sprite(new Bitmap(width, 116));
      panel.x = Math.floor((Graphics.width - width) / 2);
      panel.y = Math.floor((Graphics.height - 116) / 2);
      scene.addChild(panel);
      this.panel = panel;
    }
    const panel = this.panel, bitmap = panel.bitmap;
    const text = this.field.type === 'password' ? '••••' : String(this.field.value);
    const cancel = !!controls(this.field).cancel;
    if (panel.textShown === text && panel.hasCancel === cancel) return;
    panel.textShown = text;
    panel.hasCancel = cancel;
    bitmap.fillRect(0, 0, width, 116, '#142033');
    bitmap.fillRect(8, 8, width - 16, 48, '#314560');
    bitmap.fontSize = 22;
    bitmap.drawText(`A  编辑   ${text.slice(0, 24)}`, 18, 8, width - 36, 48, 'left');
    bitmap.drawText(cancel ? 'B  取消' : '', 0, 60, width / 2, 48, 'center');
    bitmap.drawText('X  确定', width / 2, 60, width / 2, 48, 'center');
  }
}
