import { expect, it, vi } from 'vitest';
import { StoryMonitor } from '../src/story';

function fixture(memoryUsage = vi.fn()) {
  const logs: string[] = [];
  const choice = {active:true, visible:true, renderable:true, openness:255, opacity:0, contentsOpacity:255,
    x:580, y:290, width:100, height:90, worldAlpha:1, _index:1, _list:[{name:'private'},{}],
    _windowContentsSprite:{visible:true, worldAlpha:1, renderable:true, _bitmap:{width:64,height:54}, _frame:{width:64,height:54}}};
  const msg = {_windowId:2, _choiceWindow:choice, visible:true, openness:255, _textState:{text:'private'}};
  const layer = {x:10,y:15,visible:true,worldAlpha:1,children:[msg,choice] as any[]};
  const scene = {_messageExWindows:[null,null,msg],_windowLayer:layer};
  const g = {Graphics:{width:640,height:360},SceneManager:{_scene:scene},Switch:{memoryUsage},
    $gameMap:{_interpreter:{_windowId:2,_list:[{code:402}],_index:0,_waitMode:'message'}}};
  const monitor = new StoryMonitor(g, line=>logs.push(line));
  monitor.sample(0,false);
  return {logs,monitor,layer,choice};
}

it('reads only cumulative snapshots across interval resets, including zero and stalled presents', () => {
  const usage = vi.fn().mockReturnValueOnce({totalPresents:0})
    .mockReturnValueOnce({totalPresents:810,presents:3,lastPresentAgeMs:5})
    .mockReturnValueOnce({totalPresents:810,presents:0,lastPresentAgeMs:15005});
  const {monitor,logs} = fixture(usage);
  for (const t of [500,1000,5000,15500,30500]) monitor.sample(t,false);
  expect(usage.mock.calls).toEqual([[false],[false],[false]]);
  expect(logs[0]).toContain('presents=0 ');
  expect(logs[0]).not.toContain('presentDelta');
  expect(logs[1]).toContain('presents=810 presentDelta=810 lastPresentAgeMs=5');
  expect(logs[2]).toContain('presents=810 presentDelta=0 lastPresentAgeMs=15005');
});

it('keeps wait logs on missing or throwing providers and never invents a negative delta', () => {
  const {logs,monitor} = fixture(vi.fn().mockReturnValueOnce({presents:12}).mockImplementationOnce(()=>{throw Error();})
    .mockReturnValueOnce({totalPresents:500}).mockReturnValueOnce({totalPresents:10}));
  for (const t of [500,15500,30500,45500]) monitor.sample(t,false);
  expect(logs).toHaveLength(4);
  expect(logs.slice(0,2).every(l=>l.includes('presents=unavailable'))).toBe(true);
  expect(logs.join('')).not.toContain('presentDelta');
});

it('reports child geometry, transparent frames, later overlapping windows and no text', () => {
  const {layer,choice,monitor,logs} = fixture();
  layer.children.push({_isWindow:true,visible:true,opacity:0,openness:255,x:600,y:300,width:50,height:50},
    {_isWindow:true,visible:false,openness:255,x:600,y:300,width:50,height:50});
  choice.visible = false;
  monitor.sample(500,false);
  for (const token of ['choice=true','choiceRect=580,290,100,90','choiceVisibleRect=590,305,50,55',
    'choiceLaterOverlap=2 ','choiceVisible=false','choiceOpacity=0 choiceContents=255','choiceSprite=true',
    'choiceFrame=64x54','choiceIndex=1 choiceCount=2']) expect(logs[0]).toContain(token);
  expect(logs[0]).not.toContain('private');
  expect(choice.visible).toBe(false);
  layer.children.length=0;
  monitor.sample(15500,false);
  expect(logs[1]).toContain('choiceSlot=-1 choiceVisibleRect=unknown');
});
