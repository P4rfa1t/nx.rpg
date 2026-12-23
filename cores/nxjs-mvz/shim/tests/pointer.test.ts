import { StoryMonitor } from '../src/story';
import { expect, it, vi } from 'vitest';
import { bridgeTouches, pictureMenu } from '../src/input/pointer';

it('maps nx.js touches through letterboxing, ignores false ends and releases exactly once', () => {
  const listeners: any = {}, dispatchEvent = vi.fn(), cancel = vi.fn();
  const g = { screen: { addEventListener(k: string, f: any) { listeners[k] = f; }, removeEventListener(k: string) { delete listeners[k]; } },
    document: { dispatchEvent }, Graphics: { _realScale: 1.5, _canvas: { width: 800, height: 600, offsetLeft: 160, offsetTop: 0,
      getBoundingClientRect: () => ({ left: 160, top: 0, width: 960, height: 720 }) } } };
  const remove = bridgeTouches(g, cancel);
  const t = { clientX: 640, clientY: 360, identifier: 1 };
  for (const type of ['touchstart','touchend','touchmove']) listeners[type]({ type, touches: [t] });
  listeners.touchend({type: 'touchend', touches: []});
  expect(dispatchEvent.mock.calls.map(([e]) => e.type)).toEqual(['touchstart','touchmove','touchend']);
  expect(dispatchEvent.mock.calls[0][0].touches[0]).toMatchObject({pageX: 760, pageY: 450});
  listeners.touchstart({type:'touchstart', touches:[t,t]}); listeners.touchend({type:'touchend', touches:[]});
  expect(cancel).toHaveBeenCalledOnce(); remove(); expect(Object.keys(listeners)).toHaveLength(0);
});

it('navigates visible picture menu rows but leaves isolated HUD buttons and active windows alone', () => {
  const dispatchEvent = vi.fn();
  const children = [1,2,3].map(id => ({_pictureId:id, visible:true, opacity:255, bitmap:{isReady:()=>true},
    minX:()=>10,maxX:()=>110,minY:()=>id*50,maxY:()=>id*50+40}));
  const windows: any[] = [], extended: any[] = [];
  const menu = pictureMenu({document:{dispatchEvent}, Graphics:{_canvas:{}}, $gameScreen:{getPictureCid:()=>[0,20,0,0,21,22]},
    SceneManager:{_scene:{_spriteset:{_pictureContainer:{children}},_messageExWindows:extended,_windowLayer:{children:windows}}}});
  menu(1,false); menu(0,false); menu(1,false); menu(0,true); menu(0,true); menu(0,false);
  expect(dispatchEvent.mock.calls.map(([e])=>e.type)).toEqual(['mousemove','mousemove','mousemove','mousedown','mouseup','click']);
  expect(dispatchEvent.mock.calls[3][0]).toMatchObject({pageX:60,pageY:120});
  const data = new Uint8ClampedArray(100 * 40 * 4);
  data[(20 * 100 + 42) * 4 + 3] = 255;
  Object.assign(children[1], { scale: { x: 1, y: 1 }, isValidTransparent: () => true });
  Object.assign(children[1].bitmap, {width:100,height:40,_context:{getImageData:()=>({data})}});
  menu(0,true); menu(0,false);
  expect(dispatchEvent.mock.calls.at(-3)?.[0]).toMatchObject({type:'mousedown',pageX:52,pageY:120});
  extended[8] = {pause:true}; expect(menu(0,true)).toBe(false); menu(0,false); extended.length=0;
  windows.push({visible:true,active:true,openness:255,select() {}}); expect(menu(-1,false)).toBe(false);
  windows.length=0; children.length=1; expect(menu(1,false)).toBe(false);
});

it('samples a paused extended message without leaking text or mutating the window', () => {
  const log = vi.fn(), blt = vi.fn(), destroy = vi.fn();
  const message = {pause:true, _windowId:8, visible:true, opacity:0, contentsOpacity:255,
    contents:{width:400,height:160}, _textState:{text:'private',index:4}};
  const scene = {_messageExWindows: [null,message], addChild:vi.fn((child:any)=>{child.parent=scene;}),removeChild:vi.fn()};
  const g = {SceneManager:{_scene:scene}, $gameMap:{_mapId:2,_interpreter:{_list:[{code:101}],_index:0,_waitMode:'message'}},
    Graphics:{width:745,height:400},Bitmap:class { blt=blt; fillRect(){} destroy=destroy; },Sprite:class { constructor(public bitmap:any){} }};
  const monitor = new StoryMonitor(g,log);
  for (let t=0;t<=5000;t+=100) monitor.sample(t,false);
  expect(log).toHaveBeenCalledTimes(1); expect(log.mock.calls[0][0]).toContain('mode=message window=8');
  expect(log.mock.calls[0][0]).not.toContain('private');
  monitor.preview(true); monitor.preview(true); monitor.preview(false);
  expect(blt).toHaveBeenCalledTimes(1); expect(blt.mock.calls[0][0]).toBe(message.contents);
  expect(destroy).toHaveBeenCalledOnce(); expect(message.pause).toBe(true);
  monitor.sample(6000,true); expect(log.mock.calls[1][0]).toContain('mode=form');
});
