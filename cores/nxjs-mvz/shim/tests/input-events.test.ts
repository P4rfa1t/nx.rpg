import { afterEach, expect, it, vi } from 'vitest';
import { DomShimControllerImpl } from '../src/dom';
import { SwitchInputBridgeImpl } from '../src/input';
import { bridgeTouches } from '../src/input/pointer';
import type { LaunchManifest } from '../src/types';

const g = globalThis as any;
afterEach(() => vi.unstubAllGlobals());
function setup(open?: (value:string,max:number,mode:number) => Promise<string|null>) {
  const handlers: any = {}, log = vi.fn();
  const manifest = { game: {title:'Fixture'}, input:{}, runtime:{enableTouch:true,enableSoftwareKeyboard:!!open}, video:{scalingMode:'fit'} } as LaunchManifest;
  for (const name of ['MouseEvent','UIEvent','TouchEvent','addEventListener','removeEventListener','dispatchEvent']) vi.stubGlobal(name, undefined);
  vi.stubGlobal('screen', {width:1280,height:720,addEventListener(k: string,f: any){handlers[k]=f;},removeEventListener(k:string){delete handlers[k];}});
  const dom = new DomShimControllerImpl({} as any, open, log);
  dom.install(manifest);
  const canvas = document.createElement('canvas'); canvas.id = 'GameCanvas'; canvas.width = 745; canvas.height = 400;
  document.body.appendChild(canvas);
  vi.stubGlobal('Graphics', {_canvas:canvas, _realScale:1});
  return {handlers,log,canvas,manifest,forms:dom.forms!};
}

it('delivers the Pixi mouse probe, MV press and window release even if a listener throws', () => {
  const {log,canvas,manifest} = setup();
  const seen: string[] = [];
  const children = [1,2].map(id=>({_pictureId:id, visible:true, opacity:255, bitmap:{isReady:()=>true},
    minX:()=>60,maxX:()=>140,minY:()=>id*50,maxY:()=>id*50+40}));
  vi.stubGlobal('SceneManager',{_scene:{_spriteset:{_pictureContainer:{children}}}});
  vi.stubGlobal('$gameScreen',{getPictureCid:()=>[0,42,0,0,10,11]});
  const pad = {connected:true,axes:[0,1],buttons:[{pressed:false},{pressed:false}]};
  vi.stubGlobal('navigator',{getGamepads:()=>[pad]});
  let tick!:FrameRequestCallback;
  vi.stubGlobal('requestAnimationFrame',(cb:FrameRequestCallback)=>{tick=cb;return 1;});
  vi.stubGlobal('cancelAnimationFrame',vi.fn());
  document.addEventListener('mousemove',e=>{
    if (e instanceof MouseEvent && e instanceof UIEvent && e instanceof Event && e.target===canvas) seen.push('pixi');
  },true);
  window.addEventListener('mousedown',()=>seen.push('capture'),true);
  canvas.addEventListener('mousedown',()=>{throw Error('plugin failed');},{once:true});
  canvas.addEventListener('mousedown',e=>{if(e.buttons===1 && e.pageX===100 && e.clientX>170)seen.push('canvas');});
  document.addEventListener('mousedown',()=>seen.push('game'));
  window.addEventListener('mouseup',e=>{if(e.target===canvas && e.buttons===0)seen.push('up');});
  const input = new SwitchInputBridgeImpl(); input.onDiagnostic=log; input.install(manifest,vi.fn());
  tick(1);pad.axes[1]=0; tick(2);
  for (let i=0;i<2;i++) {pad.buttons[1].pressed=true;tick(3);tick(4);pad.buttons[1].pressed=false;tick(5);}
  expect(seen).toEqual(['pixi','pixi','capture','canvas','game','up','pixi','capture','canvas','game','up']);
  expect(log).toHaveBeenCalledWith(expect.stringContaining('listenerError type=mousedown'));
  expect(log).toHaveBeenCalledWith(expect.stringContaining('pad connected=true'));
  input.dispose();
});

it('delivers TouchEvent lists to canvas and document, cancels a pair and detaches cleanly', () => {
  const {handlers,canvas}=setup(); const cancel=vi.fn(), seen:string[]=[];
  const remove=bridgeTouches(g,cancel);
  canvas.addEventListener('touchstart',e=>{
    if(e instanceof TouchEvent && e instanceof UIEvent && e.changedTouches.item(0)?.target===canvas) seen.push('canvas');
  });
  document.addEventListener('touchstart',e=>{if(e.touches[0].clientX===640) seen.push('game');});
  window.addEventListener('touchcancel',()=>seen.push('cancel'));
  const t={identifier:1,clientX:640,clientY:360};
  handlers.touchstart({type:'touchstart',touches:[t]});
  handlers.touchstart({type:'touchstart',touches:[t,t]});
  handlers.touchend({type:'touchend',touches:[]});
  expect(seen).toEqual(['canvas','game','cancel']); expect(cancel).toHaveBeenCalledOnce();
  remove(); expect(Object.keys(handlers)).toHaveLength(0);
});

it('honors cancellation and stopImmediatePropagation and preserves native types', () => {
  const {canvas,manifest}=setup();const mouse=g.MouseEvent,touch=g.TouchEvent;
  const next=vi.fn();canvas.addEventListener('mousedown',e=>{e.preventDefault();e.stopImmediatePropagation();});
  canvas.addEventListener('mousedown',next);document.addEventListener('mousedown',next);
  expect(canvas.dispatchEvent(new MouseEvent('mousedown',{bubbles:true,cancelable:true}))).toBe(false);
  expect(next).not.toHaveBeenCalled();
  new DomShimControllerImpl({} as any).install(manifest);
  expect(g.MouseEvent).toBe(mouse);expect(g.TouchEvent).toBe(touch);
});

const settle = () => new Promise(resolve => setTimeout(resolve, 10));
it('delivers the deferred Enter once to an input with a sibling counter', async () => {
  const open = vi.fn(async () => '勇者小明多');
  const {forms,log} = setup(open);
  const f = document.createElement('input'), ok = document.createElement('input'), count = document.createElement('span');
  ok.setAttribute('type','submit'); count.textContent = '0/4';
  for (const n of [f,ok,count]) document.body.appendChild(n);
  f.focus();
  const calls:string[] = [];
  for (const type of ['input','change']) f.addEventListener(type, () => calls.push(type));
  ok.onclick = () => calls.push('duplicate');
  f.addEventListener('keydown', e => { calls.push(`${e.key}/${e.keyCode}`); f.remove(); e.stopPropagation(); });
  await settle();
  expect(open).toHaveBeenCalledWith('',4,0);
  expect(calls).toEqual(['input','change','Enter/13']);
  expect(f.value).toBe('勇者小明'); expect(forms.active).toBe(false);
  expect(JSON.stringify(log.mock.calls)).not.toContain('勇者');
});
it('keeps cancel editable and sends a button click then a single form submission', async () => {
  const open = vi.fn().mockResolvedValueOnce(null).mockResolvedValueOnce('abcd');
  const {forms} = setup(open);
  const form = document.createElement('form'), f = document.createElement('input'), ok = document.createElement('button');
  f.value = 'a'; f.setAttribute('maxlength','3');
  document.body.appendChild(form); form.appendChild(f); form.appendChild(ok);
  const click = vi.fn(), submit = vi.fn(); ok.onclick = click; form.onsubmit = submit;
  f.focus(); await settle(); expect(f.value).toBe('a'); expect(click).not.toHaveBeenCalled();
  forms.poll(false,false,false); forms.poll(true,false,false); await settle();
  expect(f.value).toBe('abc'); expect(click).toHaveBeenCalledTimes(1); expect(submit).toHaveBeenCalledTimes(1);
});
it('discards detached results and respects disabled controls and prevented Enter', async () => {
  let finish!: (text:string)=>void;
  const open = vi.fn().mockImplementationOnce(()=>new Promise(r=>{finish=r;})).mockResolvedValue('new');
  setup(open);
  const f = document.createElement('input'), next = document.createElement('input'), ok = document.createElement('button');
  for (const n of [f,next,ok]) document.body.appendChild(n);
  ok.onclick = vi.fn(); next.onkeydown = e => e.preventDefault();
  next.disabled=true; next.focus(); f.focus(); await settle(); f.remove(); next.disabled=false; next.focus(); finish('old'); await settle();
  expect(f.value).toBe(''); expect(next.value).toBe('new'); expect(ok.onclick).not.toHaveBeenCalled();
});
it('prefers native keyboard and clips without splitting surrogate pairs', async () => {
  vi.stubGlobal('SceneManager',{_currentTime:10,_getTimeInMsWithoutMobileSafari:()=>5000});
  const native = vi.fn().mockReturnValueOnce('甲😀').mockReturnValueOnce(null);
  vi.stubGlobal('Switch',{nxrpgForm:native}); vi.stubGlobal('navigator',{get virtualKeyboard(){throw Error('inline');}});
  const input = new SwitchInputBridgeImpl();
  expect(await input.openSoftwareKeyboard('初',2,2)).toBe('甲');
  expect(native).toHaveBeenCalledWith('初',2,2);
  expect(g.SceneManager._currentTime).toBe(5000);
  expect(await input.openSoftwareKeyboard('old',8)).toBeNull();
});
it('accepts submit after geometry hides and distinguishes an inline cancel', async () => {
  vi.stubGlobal('Switch',{});
  let accept = true;
  const k = Object.assign(new EventTarget(),{boundingRect:{width:0},value:'',show(){
    for (const width of [1280,0]) { this.boundingRect.width=width; k.dispatchEvent(new Event('geometrychange')); }
    if (accept) { this.value='ok'; k.dispatchEvent(new Event('submit')); }
  }});
  vi.stubGlobal('navigator',{virtualKeyboard:k});
  const input = new SwitchInputBridgeImpl();
  expect(await input.openSoftwareKeyboard('',5)).toBe('ok'); accept=false;
  expect(await input.openSoftwareKeyboard('old',5)).toBeNull();
});

it('renders the cancelled password field masked and routes touch to the game cancel button', async () => {
  const {forms} = setup(async()=>null);
  const draw = vi.fn(), remove = vi.fn();
  vi.stubGlobal('Bitmap',class { constructor(public width:number){} fillRect(){} drawText=draw; });
  vi.stubGlobal('Sprite',class { constructor(public bitmap:any){} });
  const scene = {addChild(p:any){p.parent=scene;},removeChild:remove};
  vi.stubGlobal('SceneManager',{_scene:scene});
  vi.stubGlobal('Graphics',{width:745,height:400,_canvas:{getBoundingClientRect:()=>({left:0,top:0,width:745,height:400})}});
  const f = document.createElement('input'), back=document.createElement('button');
  f.type='password'; f.value='private'; back.textContent='取消'; back.onclick=()=>f.remove();
  document.body.appendChild(f); document.body.appendChild(back); f.focus(); await settle();
  forms.poll(false,false,false); expect(draw).toHaveBeenCalled(); expect(JSON.stringify(draw.mock.calls)).not.toContain('private');
  forms.touch(240,224); expect(forms.active).toBe(false); expect(remove).toHaveBeenCalledOnce();
});
