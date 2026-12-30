// Run the exact same script under the JSC C API and Node --jitless.
// No graphics or I/O. Check the result before comparing medians.
(() => {
  class Event {
    constructor(x) { this.x=x; this._starting=false; }
    isStarting() { return this._starting; }
  }
  const events = Array.from({length:164}, (_,i) => new Event(i));
  const read = events[0].isStarting;
  const stock = () => {
    const list=[];
    for(let i=0,n=events.length;i<n;i++) if(events[i]) list.push(events[i]);
    return list.some(e=>e.isStarting());
  };
  const direct = () => {
    for(let i=0,n=events.length;i<n;i++) {
      const event=events[i];
      if (!event) continue;
      if (event.isStarting !== read) return stock();
      if (event._starting) return true;
    }
    return false;
  };
  const samples=[[],[]];
  let expected;
  for(let k=0;k<20;k++) {
    const mode=[0,1,1,0][k%4], query=mode?direct:stock;
    let sum=0;
    const start=Date.now();
    for(let frame=0;frame<32;frame++) {
      const active=events[(frame*31)%events.length];
      active._starting=frame%4===0;
      for(let j=0;j<330;j++) sum+=query()?active.x+1:0;
      active._starting=false;
    }
    const elapsed=Date.now()-start;
    if(expected===undefined) expected=sum;
    if(sum!==expected || !sum) throw Error('result mismatch');
    if(k>=4) samples[mode].push(elapsed);
  }
  const result=JSON.stringify({frames:32,checksum:expected,samples});
  if(typeof process!=='undefined') process.stdout.write(result+'\n');
  return result;
})()
