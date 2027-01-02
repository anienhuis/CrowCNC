// Exercise the dashboard's actual Terminal code offline with a scripted HTTP server.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const path = require('node:path');
const page = fs.readFileSync(path.resolve(__dirname, '../../src/network/lan_jobs.cpp'), 'utf8');
const script = page.slice(page.indexOf('const actionHeaders='), page.indexOf('})();',page.indexOf('const panelTerminal='))+5);
const keys=['?','$$','$G','$I'].map(query=>({dataset:{query}}));
const el={};
const by=id=>el['terminal-'+id]??={value:'',textContent:'',querySelectorAll:()=>keys};
const requests=[];
let accept=false;
const ctx={document:{getElementById:id=>by(id.substring(9))}, URLSearchParams,
  AbortSignal,setTimeout:fn=>fn(),confirm:()=>accept,
  fetch:async(url,options)=>{
    requests.push([url,options]);
    if(options.method==='POST'){
      assert.equal(Object.values(options.headers)[0],'1');
      return {status:202,text:async()=>'12'};
    }
    assert.equal(url,'/jobs/terminal?ticket=12');
    if(requests.length===2)return {status:202};
    return {status:200,ok:true,text:async()=>'ok\n$103=177.778\nok'};
  }};
const term=vm.runInNewContext(script+'\npanelTerminal',ctx);
async function enter(command){
  by('line').value=command;
  by('form').onsubmit({preventDefault(){}});
  await new Promise(r=>setImmediate(r));
}
(async()=>{
  const idle={idle:true,connected:true,readOnly:true,motionEnabled:true};
  for(const state of [null,{...idle,running:true},{...idle,setupBusy:true},{...idle,idle:false}]){
    term.state(state);await enter('$$');assert(by('send').disabled);
  }
  term.state(idle);
  for(const bad of ['G0 X20','$RST=*','$H','$103=1!','$103=1\nG1','$103=1\u0018'])await enter(bad);
  await enter('$103=177.778');assert.equal(requests.length,0);
  accept=true;
  await enter('$103=177.778');
  assert.equal(requests.length,3);
  assert.equal(requests[0][1].body.get('command'),'$103=177.778');
  assert(by('log').textContent.includes('> $103=177.778\nok\n$103=177.778\nok'));
  by('line').onkeydown({key:'ArrowUp',preventDefault(){}});
  assert.equal(by('line').value,'$103=177.778');
  by('clear').onclick();assert.equal(by('log').textContent,'');
  await keys[1].onclick();assert.equal(requests[3][1].body.get('command'),'$$');
  console.log('PASS: dashboard offline, busy, rejected input, write confirmation, readback, history and shortcuts');
})().catch(e=>{console.error(e);process.exitCode=1});
