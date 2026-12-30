// Match MV primitives only. Plugins keep their own update methods and aliases.
function source(fn: unknown) {
  return typeof fn === 'function' ? Function.prototype.toString.call(fn).replace(/\s/g, '') : '';
}

// Install before plugins. Some libraries use six-bit Base64 directly or
// substitute a different compressor. Preserve their methods and aliases.
export function installMvSaveCodec(g: any) {
  const codec = g.LZString, native = g.__nxMvCompress;
  const encode = codec?.compressToBase64, compress = codec?.compress;
  const decode = codec?.decompressFromBase64;
  if (typeof native !== 'function' || typeof compress !== 'function' || typeof decode !== 'function' ||
      !source(encode).includes('LZString.compress(') || codec._compress) return;
  try {
    for (const s of ['', '保存🍵かな', 'abc'.repeat(800)]) {
      if (encode.call(codec, s) !== native(s)) return;
    }
  } catch { return; }
  codec.compressToBase64 = function (this: any, s: string) {
    if (this === codec && codec.compress === compress && codec.decompressFromBase64 === decode &&
        typeof s === 'string' && s.length >= 4096 && s.length <= 16777216) {
      try {
        const result = native(s);
        // Protect existing saves even for a customized legacy codec.
        if (decode.call(codec, result) === s) return result;
      } catch { /* Use the original compressor on resource pressure. */ }
    }
    return encode.apply(this, arguments);
  };
}

export function installMvChildren(g: any) {
  const each = 'this.children.forEach(function(child){if(child.update){child.update();}});';
  const sprite = g.Sprite?.prototype;
  let emptyUpdate: Function | undefined;
  if (source(sprite?.update) === `function(){${each}}`) {
    const original = sprite.update;
    emptyUpdate = sprite.update = function (this: any) {
      if (this.children.length) return original.call(this);
    };
  }
  const window = g.Window?.prototype;
  if (source(window?.update) === `function(){if(this.active){this._animationCount++;}${each}}`) {
    window.update = function () {
      if (this.active) ++this._animationCount;
      const children = this.children;
      for (let i = 0, n = children.length; i < n; ++i) {
        if (!(i in children)) continue;
        const child = children[i];
        const update = child.update;
        if (update && (update !== emptyUpdate || child.children.length)) update.call(child);
      }
    };
  }
}

export function installMvUpdates(g: any) {
  const map = g.Game_Map?.prototype;
  if (source(map?.events) === 'function(){returnthis._events.filter(function(event){return!!event;});}') {
    const original = map.events;
    map.events = function () {
      const events = this._events;
      if (!Array.isArray(events) || events.filter !== Array.prototype.filter ||
          events.constructor !== Array) return original.call(this);
      // A lighting plugin may query this list several times per light. Never
      // share the result: scripts can splice it or spawn events during update.
      const out = [];
      for (let i = 0, n = events.length; i < n; ++i) {
        const event = events[i];
        if (event) out.push(event);
      }
      return out;
    };
    const list = map.events, query = map.isAnyEventStarting;
    const starting = g.Game_Event?.prototype?.isStarting;
    if (source(query) === 'function(){returnthis.events().some(function(event){returnevent.isStarting();});}' &&
        source(starting) === 'function(){returnthis._starting;}') {
      // Movement plugins can ask twice per stationary event. Read live flags
      // on every query: an earlier event can start or clear a later one.
      map.isAnyEventStarting = function () {
        const events = this._events;
        if (this.events !== list || !Array.isArray(events) || events.constructor !== Array ||
            events.filter !== Array.prototype.filter) return query.call(this);
        for (let i = 0, n = events.length; i < n; ++i) {
          const event = events[i];
          if (!event) continue;
          // Before executing any plugin code, restore MV's snapshot semantics.
          if (event.isStarting !== starting) return query.call(this);
          if (event._starting) return true;
        }
        return false;
      };
    }
  }
  // Some MV builds snap camera offsets via parseFloat(Math.floor(...)).
  // Cache only when the tile getter is a constant and coordinates still match.
  for (const [axis, tile] of [['X', 'Width'], ['Y', 'Height']]) {
    const key = 'display' + axis, field = '_' + key, dim = 'tile' + tile;
    const getSize = map?.[dim], display = map?.[key];
    if (!/^function\(\)\{return[1-9]\d*;\}$/.test(source(getSize)) ||
        source(display) !== `function(){returnparseFloat(Math.floor(this.${field}*this.${dim}()))/this.${dim}();}`) continue;
    let last: number | undefined, result = 0;
    map[key] = function () {
      const pos = this[field];
      if (typeof pos !== 'number' || this[dim] !== getSize) return display.call(this);
      if (pos !== last) { result = display.call(this); last = pos; }
      return result;
    };
  }
  const base = g.Window_Base?.prototype;
  if (source(base?.update) === 'function(){Window.prototype.update.call(this);this.updateTone();this.updateOpen();this.updateClose();this.updateBackgroundDimmer();}' &&
      source(base.updateOpen) === 'function(){if(this._opening){this.openness+=32;if(this.isOpen()){this._opening=false;}}}' &&
      source(base.updateBackgroundDimmer) === 'function(){if(this._dimmerSprite){this._dimmerSprite.opacity=this.openness;}}') {
    const {updateOpen, updateBackgroundDimmer} = base;
    base.update = function () {
      g.Window.prototype.update.call(this);
      this.updateTone();
      if (this._opening || this.updateOpen !== updateOpen) this.updateOpen();
      this.updateClose();
      if (this._dimmerSprite || this.updateBackgroundDimmer !== updateBackgroundDimmer) this.updateBackgroundDimmer();
    };
  }
  const sprite = g.Sprite_Character?.prototype, character = g.Game_CharacterBase?.prototype;
  // A plugin can loop balloons from endBalloon even when no sprite exists.
  // Leave that call and all pending animation transitions intact.
  if (source(sprite?.updateAnimation) === 'function(){this.setupAnimation();if(!this.isAnimationPlaying()){this._character.endAnimation();}if(!this.isBalloonPlaying()){this._character.endBalloon();}}' &&
      source(sprite.setupAnimation) === 'function(){if(this._character.animationId()>0){varanimation=$dataAnimations[this._character.animationId()];this.startAnimation(animation,false,0);this._character.startAnimation();}}' &&
      source(character?.animationId) === 'function(){returnthis._animationId;}' &&
      source(character.endAnimation) === 'function(){this._animationPlaying=false;}' &&
      source(sprite.isAnimationPlaying) === 'function(){returnthis._animationSprites.length>0;}') {
    const {setupAnimation, isAnimationPlaying} = sprite;
    const {animationId, endAnimation} = character;
    sprite.updateAnimation = function () {
      const c = this._character;
      if (c._animationId !== 0 || this.setupAnimation !== setupAnimation || c.animationId !== animationId) this.setupAnimation();
      if ((this.isAnimationPlaying !== isAnimationPlaying || this._character.endAnimation !== endAnimation ||
          this._character._animationPlaying !== false) && !this.isAnimationPlaying()) this._character.endAnimation();
      if (!this.isBalloonPlaying()) this._character.endBalloon();
    };
  }
}

// Install before aliases are taken. Always run cursor checks and plugin
// handlers. Only collapse the three stock input gates on a closed window.
export function installMvSelection(g: any) {
  const p = g.Window_Selectable?.prototype;
  const win = g.Window?.prototype;
  if (source(p?.update) !== 'function(){Window_Base.prototype.update.call(this);this.updateArrows();this.processCursorMove();this.processHandling();this.processWheel();this.processTouch();this._stayCount++;}' ||
      source(p.isOpenAndActive) !== 'function(){returnthis.isOpen()&&this.active;}' ||
      source(win?.isOpen) !== 'function(){returnthis._openness>=255;}' ||
      source(p.processHandling) !== "function(){if(this.isOpenAndActive()){if(this.isOkEnabled()&&this.isOkTriggered()){this.processOk();}elseif(this.isCancelEnabled()&&this.isCancelTriggered()){this.processCancel();}elseif(this.isHandled('pagedown')&&Input.isTriggered('pagedown')){this.processPagedown();}elseif(this.isHandled('pageup')&&Input.isTriggered('pageup')){this.processPageup();}}}" ||
      source(p.processWheel) !== 'function(){if(this.isOpenAndActive()){varthreshold=20;if(TouchInput.wheelY>=threshold){this.scrollDown();}if(TouchInput.wheelY<=-threshold){this.scrollUp();}}}' ||
      source(p.processTouch) !== 'function(){if(this.isOpenAndActive()){if(TouchInput.isTriggered()&&this.isTouchedInsideFrame()){this._touching=true;this.onTouch(true);}elseif(TouchInput.isCancelled()){if(this.isCancelEnabled()){this.processCancel();}}if(this._touching){if(TouchInput.isPressed()){this.onTouch(false);}else{this._touching=false;}}}else{this._touching=false;}}') return;
  const {isOpenAndActive, processHandling, processWheel, processTouch} = p;
  const isOpen = win.isOpen;
  p.update = function () {
    g.Window_Base.prototype.update.call(this);
    this.updateArrows();
    this.processCursorMove();
    if (this._openness < 255 && this.isOpen === isOpen && this.isOpenAndActive === isOpenAndActive &&
        this.processHandling === processHandling && this.processWheel === processWheel && this.processTouch === processTouch) {
      this._touching = false;
    } else {
      this.processHandling();
      this.processWheel();
      this.processTouch();
    }
    this._stayCount++;
  };
}
