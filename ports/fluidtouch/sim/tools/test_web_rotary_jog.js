// Offline browser integration: no network, UART or live motion endpoints.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const page = fs.readFileSync(path.resolve(__dirname, '../../src/network/lan_jobs.cpp'), 'utf8');
const part=(a,b)=>{
  const start=page.indexOf(a);
  const end=page.indexOf(b,start);
  assert(start>=0&&end>start);
  return page.slice(start,end);
};
const buttons=['-','+'].map(direction=>({dataset:{setup:'jog',axis:'A',direction},disabled:true}));
const fields={'a-jog':{querySelectorAll:()=>buttons},'a-position':{},'a-limit':{},
  'step-a':{replaceChildren(...options){this.options=options}},
  'feed-a':{reportValidity(){return this.value>=50&&this.value<=this.max}}};
const requests=[];
const context={
  document:{getElementById:id=>fields[id],querySelectorAll:()=>buttons},
  Option:class{constructor(text,value){this.text=text;this.value=value}},
  setupResult:{},actionHeaders:{'X-CrowPanel-Action':'1'},URLSearchParams,wcs:{},
  fetch:async(url,req)=>{
    assert.equal(url,'/jobs/setup');
    assert.equal(req.method,'POST');
    assert.equal(Object.values(req.headers)[0],'1');
    requests.push(Object.fromEntries(req.body));
    return {text:async()=>'queued'};
  }};
const run=script=>vm.runInNewContext(script,context);
run(part('const aJog=', 'let historyRevision;'));
const disable=part("for(const b of document.querySelectorAll('[data-setup]')){","for(const b of document.querySelectorAll('[data-action]'))");
function state(s){
  context.s=s;
  run('{const setupReady=s.idle&&!s.setupBusy&&s.connected&&s.motionEnabled;showRotaryJog(s);'+disable+'}');
}
const ctrl={connected:true,motionEnabled:true,idle:true,aJog:{list:'0.1,1,5,10,45,90',step:1,feed:1000,limit:1000,ready:true,position:1}};
async function main(){
  state({});
  assert(fields['a-jog'].hidden);
  state(ctrl);
  assert.equal(fields['step-a'].value,'1');
  assert.equal(fields['a-position'].textContent.includes('1.000°'),true);
  assert.deepEqual(fields['step-a'].options.map(o=>o.value),ctrl.aJog.list.split(','));
  fields['step-a'].value='90';
  for(const s of [{...ctrl,idle:false},{...ctrl,setupBusy:true},{...ctrl,connected:false},
      {...ctrl,aJog:{...ctrl.aJog,ready:false}},{...ctrl,aJog:{...ctrl.aJog,limit:0}}]){
    state(s);buttons[0].onclick();assert(buttons.every(b=>b.disabled));
  }
  assert.equal(requests.length,0);
  state(ctrl);
  fields['feed-a'].value=1001;
  buttons[1].onclick();assert.equal(requests.length,0);
  for(const [ix,value] of [[1,'90'],[0,'45']]){
    fields['step-a'].value=value;fields['feed-a'].value=750;
    state(ctrl);
    buttons[ix].onclick();
    state(ctrl);
    buttons[ix].onclick();
    assert(buttons.every(b=>b.disabled));
    await new Promise(resolve=>setImmediate(resolve));
    assert.deepEqual(requests[requests.length-1],{axis:'A',action:'jog',step:value,feed:'750',direction:ix?'+':'-'});
  }
  assert.equal(requests.length,2);
  console.log('PASS: six web presets, feed limit, signed requests, duplicate taps, busy, disabled axis, offline');
}
main().catch(error=>{console.error(error.message);process.exitCode=1});