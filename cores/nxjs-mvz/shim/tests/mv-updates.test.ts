import { expect, it, vi } from 'vitest';
import { installMvChildren, installMvUpdates } from '../src/perf/mv-updates';
import { PerformanceControllerImpl } from '../src/perf';

// Recreate classic-script function syntax including anonymous functions.
const method = (code: string) => Function('return function(){' + code + '}')();

it('keeps child order, removal, active animation and deferred additions', () => {
  const each = 'this.children.forEach(function(child){if(child.update){child.update();}});';
  const sprite = {update:method(each)}, win = {update:method('if(this.active){this._animationCount++;}'+each)};
  const plugin = vi.fn(), original = sprite.update;
  installMvChildren({Sprite:{prototype:sprite},Window:{prototype:win},WindowLayer:{prototype:{update:plugin}}});
  expect(sprite.update).not.toBe(original);
  const calls: number[]=[];
  const children:any[]=[{update(){ calls.push(1);delete children[1];children.push({update(){calls.push(4)}}) }},
    {update(){calls.push(2)}},{update(){calls.push(3)}}];
  const w={active:true,_animationCount:1,children};
  win.update.call(w);
  expect(w._animationCount).toBe(2);
  expect(calls).toEqual([1,3]);
  sprite.update.call(w);
  expect(calls).toEqual([1,3,1,3,4]);
});

it('keeps independent event snapshots including dynamic spawn and removal', () => {
  const original=method('return this._events.filter(function(event){return !!event;});');
  const map:any={events:original,_events:[null,1,,3]};
  installMvUpdates({Game_Map:{prototype:map}});
  expect(map.events).not.toBe(original);
  const old=map.events();map._events[1]=null;map._events.push(5);
  expect(old).toEqual([1,3]);
  map.events().pop();expect(map.events()).toEqual([3,5]);
  map._events.filter=()=>[7];expect(map.events()).toEqual([7]);
});

it('updates open and close transitions and invokes overrides even while closed', () => {
  const w:any={update:method('Window.prototype.update.call(this);this.updateTone();this.updateOpen();this.updateClose();this.updateBackgroundDimmer();'),
    updateOpen:method('if(this._opening){this.openness+=32;if(this.isOpen()){this._opening=false;}}'),
    updateClose:method('if(this._closing){this.openness-=32;if(this.isClosed()){this._closing=false;}}'),
    updateBackgroundDimmer:method('if(this._dimmerSprite){this._dimmerSprite.opacity=this.openness;}'),
    updateTone:vi.fn(),isOpen:()=>true,isClosed:()=>true,_opening:true,openness:223,_dimmerSprite:{}};
  const update=vi.fn();installMvUpdates({Window:{prototype:{update}},Window_Base:{prototype:w}});
  w.update();expect(w._dimmerSprite.opacity).toBe(255);expect(w._opening).toBe(false);
  w._closing=true;w.openness=32;w.update();expect(w.openness).toBe(0);
  w.updateOpen=vi.fn();w.update();expect(w.updateOpen).toHaveBeenCalledOnce();
  expect(update).toHaveBeenCalledTimes(3);expect(w.updateTone).toHaveBeenCalledTimes(3);
});

it('honours pending animations, end callbacks and balloon loops on idle sprites', () => {
  const character:any={animationId:method('return this._animationId;'),endAnimation:method('this._animationPlaying=false;'),
    _animationId:0,_animationPlaying:false,endBalloon:vi.fn()};
  const sp:any={_character:character,_animationSprites:[],isBalloonPlaying:()=>false,
    updateAnimation:method('this.setupAnimation();if(!this.isAnimationPlaying()){this._character.endAnimation();}if(!this.isBalloonPlaying()){this._character.endBalloon();}'),
    setupAnimation:method('if(this._character.animationId()>0){var animation=$dataAnimations[this._character.animationId()];this.startAnimation(animation,false,0);this._character.startAnimation();}'),
    isAnimationPlaying:method('return this._animationSprites.length>0;')};
  const old=sp.updateAnimation;
  installMvUpdates({Sprite_Character:{prototype:sp},Game_CharacterBase:{prototype:character}});
  expect(sp.updateAnimation).not.toBe(old);
  sp.updateAnimation();expect(character.endBalloon).toHaveBeenCalledOnce();
  character._animationPlaying=true;sp.updateAnimation();expect(character._animationPlaying).toBe(false);
  sp.setupAnimation=vi.fn();character.endAnimation=vi.fn();sp.updateAnimation();
  expect(sp.setupAnimation).toHaveBeenCalledOnce();expect(character.endAnimation).toHaveBeenCalledOnce();
  sp._animationSprites.push({});sp.updateAnimation();expect(character.endAnimation).toHaveBeenCalledOnce();
});

it('measures lightmask calls only in the probe and keeps flicker updates and return values', () => {
  class Mask { count=0;update(){return ++this.count} }
  class Layers { _lightmask!:Mask;createLightmask(){this._lightmask=new Mask();return 17} }
  const g:any={Spriteset_Map:Layers,__nxMapProbe:true};
  new PerformanceControllerImpl().observeScene({},g);
  const layer=new Layers();expect(layer.createLightmask()).toBe(17);
  expect(layer._lightmask.update()).toBe(1);expect(layer._lightmask.update()).toBe(2);
  expect(JSON.parse(g.__nxMapSample())).toHaveProperty('lighting');
  expect(JSON.parse(g.__nxMapSample())).toEqual({});
});

it('tracks fractional camera movement and defers to custom tile dimensions', () => {
  const display = method('return parseFloat(Math.floor(this._displayX*this.tileWidth()))/this.tileWidth();');
  const map:any={displayX:display,tileWidth:method('return 48;'),_displayX:1.501};
  installMvUpdates({Game_Map:{prototype:map}});
  expect(map.displayX).not.toBe(display);
  for(const x of [1.501,1.501,1.53,-0.1,0]) {
    map._displayX=x;expect(map.displayX()).toBe(display.call(map));
  }
  map._displayX=1.53;map.displayX();map.tileWidth=()=>32;
  expect(map.displayX()).toBe(display.call(map));
});

it('observes immediate start changes, spawns and plugin snapshot mutations', () => {
  const query = method('return this.events().some(function(event){return event.isStarting();});');
  const base = {isStarting:method('return this._starting;')};
  const a = Object.create(base), b = Object.create(base);
  const map:any = {events:method('return this._events.filter(function(event){return !!event;});'),
    isAnyEventStarting:query,_events:[null,,a]};
  installMvUpdates({Game_Map:{prototype:map},Game_Event:{prototype:base}});
  expect(map.isAnyEventStarting).not.toBe(query);
  expect(map.isAnyEventStarting()).toBe(false);
  a._starting=true;expect(map.isAnyEventStarting()).toBe(true);
  a._starting=false;b._starting=true;map._events.push(b);
  expect(map.isAnyEventStarting()).toBe(true);
  a.isStarting=vi.fn(()=>{map._events.pop();return false});
  expect(map.isAnyEventStarting()).toBe(true);
  expect(a.isStarting).toHaveBeenCalledOnce();
  expect(map.isAnyEventStarting()).toBe(false);
  map.events=()=>[b];expect(map.isAnyEventStarting()).toBe(true);
});
