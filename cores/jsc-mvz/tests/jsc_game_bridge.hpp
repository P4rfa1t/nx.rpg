#pragma once
// Diagnostic runtime. Only the native reader can reach the selected content
// root. Saves and settings disappear when this context is destroyed.
namespace nxrpg::jsc_mvz {
inline constexpr auto gameBridge=R"JS(
((g,io)=>{
g.__nxMapProbe=true;g.__nxJscRuntime=true;
  g.__nxMvCompress=s=>io('mvCompress',s);
const root='sdmc:/switch/nx.rpg/',saved=new Map(),dirs=new Set(),log=root+'logs/test.log';
const game=root+'games/test', save=root+'saves/test';
const manifest={schemaVersion:1,sessionId:'test',returnTo:'',logPath:log,
 game:{id:'test',title:'MV/MZ',engine:io('engine'),core:'jsc-mvz',gamePath:game,contentRoot:game+'/www',savePath:save,execName:'Game'},
 assets:{rtpPath:'',fallbackFontPath:''},runtime:{encoding:'utf-8',rgssVersion:0,cpuProfile:'system_default',enableTouch:true,enableSoftwareKeyboard:true},
 video:{scalingMode:'fit',integerScale:true,vsync:true,showFps:false},
 input:{profile:'default',swapConfirmCancel:false,analogDash:false,menu:'X',pageUp:'L',pageDown:'R',auxiliary:'Y',exitCombo:['L','R','PLUS']},
 coreOptions:{mvz:{runtime:'jsc-mvz',gfxBackend:'auto',renderer:'webgl2',pretendNwjs:true,maxTextureSize:4096}}};
const write=(p,v)=>{if(!p.startsWith(save+'/'))throw Error('Read-only game path');saved.set(p,new Uint8Array(v).slice().buffer);io('log','temporary save bytes='+v.byteLength)};
const path=p=>p.startsWith(game+'/')?p.slice(game.length+1):null;
g.__nx_utf8_encode=s=>new Uint8Array(io('encode',s));g.__nx_utf8_decode=b=>b.byteLength?io('decode',b):'';
g.__nx_log=(level,line)=>io('log',String(line));
g.Switch={readFileSync(p){if(p===root+'runtime/launch.json')return io('encode',JSON.stringify(manifest));if(saved.has(p))return saved.get(p).slice(0);return path(p)==null?null:io('read',path(p))},
 async readFile(p){return Switch.readFileSync(p)},
 statSync(p){if(saved.has(p))return {size:saved.get(p).byteLength,mode:32768,mtime:0};if(dirs.has(p))return {size:0,mode:16384,mtime:0};return path(p)==null?null:io('stat',path(p))},
 readDirEntriesSync(p){p=p.replace(/\/+$/,'');if(dirs.has(p))return [...saved.keys()].filter(k=>k.startsWith(p+'/')).map(k=>({name:k.slice(p.length+1),isFile:true,isDirectory:false}));return path(p)==null?null:io('list',path(p))},
 readDirSync(p){return Switch.readDirEntriesSync(p)?.map(e=>e.name)??null},
 mkdirSync(p){if(p===save||p.startsWith(save+'/'))dirs.add(p);else if(p!==root+'logs')throw Error('Read-only directory')},
 writeFileSync:write,nxrpgWriteSaveSync:write,renameSync(p,q){if(!saved.has(p))throw Error('Missing save');write(q,saved.get(p));saved.delete(p)},removeSync(p){return saved.delete(p)},
 appendFileSync(p,data){if(p!==log)throw Error('Read-only log path');io('log',__nx_utf8_decode(data))},
 addGameFontFallback(name,data){return data.byteLength?io('font',data):false},nxrpgUtf8:g.__nx_utf8_decode,exit(){io('exit')},nxrpgForm(initial,max){return io('form',String(initial),max)}};
g.__nx_audio_decode_async=async b=>io('audioAsync',b);
g.__nx_stream_playing=id=>io('streamStatus',id);
  g.__nx_audio_play=(...a)=>io('play',...a);g.__nx_audio_update=(...a)=>io('update',...a);g.__nx_audio_stop=id=>io('stop',id);
})(globalThis,__game_io);
)JS";
}
