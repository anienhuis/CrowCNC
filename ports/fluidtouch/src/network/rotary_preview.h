R"rotary(
<dialog id="rotary-view" style="background:#102632;color:white;width:min(860px,92vw);padding:16px;border:0;border-radius:14px;box-sizing:border-box">
<style>
#rotary-view{font:15px system-ui;max-height:94dvh}
#rotary-view::backdrop{background:#041221bc}
#rotary-view button,#rotary-view select,#rotary-view input{font:inherit;min-height:32px;padding:4px 8px;border-radius:6px;border:1px solid #557184;background:#203f50;color:#fff;box-sizing:border-box}
#rotary-view #rot-play{background:#73dece;color:#12323b;font-weight:700}
#rotary-view .actions,#rot-settings{display:flex;gap:6px;flex-wrap:wrap;align-items:center}
#rot-settings input{width:76px}
#rotary-view p{margin:8px 0}
#rotary-view h2{margin:0;color:white}
#rotary-view small{color:#c2d4df}
#rot-warn{color:#ffc475}
#rot-time{accent-color:#6ce5cb}
#rot-map{display:block;touch-action:none;cursor:grab;border-radius:9px;background:#091a27}
#rotary-view summary{cursor:pointer;padding:6px 0}
</style>
<button id="rot-close" style="float:right">Close</button>
<h2>3D rotary simulator</h2>
<p id="rot-name"></p>
<details><summary>Stock, ball nose and fixtures · mm</summary>
<div id="rot-settings">
<select id="rot-shape" aria-label="Stock"><option>Round</option><option>Square</option></select>
<label>Diameter / side <input id="rot-dia" type="number" value="25.4" step="any"></label>
<label>Length <input id="rot-len" type="number" value="100" step="any"></label>
<label>Left X <input id="rot-left" type="number" value="0" step="any"></label>
<label>Ball Ø <input id="rot-bit" type="number" value="3.175" step="any"></label>
<label>Jaw overlap <input id="rot-jaw" type="number" value="0" step="any"></label>
<label>Tail keep-out <input id="rot-tail" type="number" value="0" step="any"></label>
<select id="rot-zero" aria-label="Z zero"><option value="0">Z0 at center</option><option value="1">Z0 at top face</option></select>
</div></details>
<p id="rot-state" role="status"></p>
<div id="rot-body" hidden>
<canvas id="rot-map" width="1000" height="430" style="width:100%" aria-label="Rotating stock, chuck, tail center and ball nose"></canvas>
<input id="rot-time" type="range" min="0" step=".001" style="width:100%" aria-label="Move through job">
<div class="actions"><button id="rot-play">Play</button><button id="rot-prev">‹ Step</button><button id="rot-next">Step ›</button><button id="rot-start">Restart</button><button id="rot-end">Finish</button>
<select id="rot-speed" aria-label="Playback speed"><option value=".25">¼×</option><option selected value="1">1×</option><option value="4">4×</option><option value="12">12×</option></select>
<button id="rot-home">Reset view</button><button id="rot-pan">Pan: off</button><button id="rot-in">+</button><button id="rot-out">−</button></div>
<p id="rot-warn"></p>
<small>Drag to orbit · wheel to zoom · Shift-drag to pan. Amber stock, pale cuts. Timing is illustrative.</small>
</div>
<p><small>Verify stock and tool settings. Assumes A about X, initial A0 and centered Y0. Approximate radial removal from first known X/Z. Fixtures are schematic. Warnings cover axial zones and nominal rapid entry only. No holder, machine travel or clearance validation.</small></p>
</dialog>
<script>
(()=>{
function rotaryParse(text){
  if(text.length>2097152)throw Error('Preview limit is 2 MiB.');
  let x,z,a=0,mode,mm=false,absolute=false,wcs,end=false,seenA=false;
  const moves=[];
  let line=0;
  function fail(reason){throw Error('Line '+line+' — '+reason)}
  for(let raw of text.split(/\r?\n/)){
    line++;
    let s=raw.toUpperCase().replace(/\([^()]*\)/g,' ').split(';')[0].trim();
    if(!s||s==='%')continue;
    if(end)fail('Data after program end');
    const axes={};let explicit=false;
    while(s){
      const token=/^([A-Z])\s*([+-]?(?:\d+\.?\d*|\.\d+))/.exec(s);
      if(!token)fail('Unsupported syntax');
      s=s.slice(token[0].length).trimStart();
      const k=token[1],v=Number(token[2]);
      if(!Number.isFinite(v)||Math.abs(v)>1e7)fail('Value outside preview range');
      if(k==='G'){
        if(v===0||v===1){if(explicit)fail('Multiple motion codes');mode=v;explicit=true}
        else if(v===21)mm=true;
        else if(v===90)absolute=true;
        else if(v>=54&&v<=59&&Number.isInteger(v)){
          if((wcs&&v!==wcs)||(!wcs&&(x!==undefined||z!==undefined||seenA)))fail('Work offset change');
          wcs=v;
        }else if(![17,40,49,80,93,94].includes(v))fail('Unsupported G'+v);
        if(v===80)mode=undefined;
      }else if(k==='M'){
        if([2,30].includes(v))end=true;
        else if(![0,1,3,4,5,6,7,8,9].includes(v))fail('Unsupported M'+v);
      }else if('XYZA'.includes(k)){
        if(k in axes)fail('Duplicate '+k);
        axes[k]=v;
      }else if(!'NFST'.includes(k))fail('Unsupported '+k);
    }
    if(!Object.keys(axes).length)continue;
    if(!mm||!absolute||mode===undefined)fail('Expected G21, G90 and G0/G1');
    if(axes.Y)fail('Only centered Y0 paths supported');
    const X=axes.X??x,Z=axes.Z??z,A=axes.A??a;
    if(A!==a)seenA=true;
    if(x!==undefined&&z!==undefined&&(X!==x||Z!==z||A!==a)){
      if(moves.length>=20000)fail('Preview limit is 20,000 moves');
      moves.push({line,x,z,a,X,Z,A,mode});
    }else if((x===undefined||z===undefined)&&((mode===1)||(A!==a&&A!==0)))fail('Establish X and Z before cutting or turning');
    x=X;z=Z;a=A;
  }
  if(!seenA||!moves.length)throw Error('No supported rotary moves found.');
  return moves;
}
const el=id=>document.getElementById('rot-'+id),dialog=document.getElementById('rotary-view'),
  slider=el('time'),ctx=el('map').getContext('2d'),play=el('play');
let moves=[],pos=0,frame=0,last,request;
function stop(){cancelAnimationFrame(frame);frame=0;play.textContent='Play'}
function showError(e){stop();el('body').hidden=true;el('state').textContent=e.message}
// A height field in stock coordinates. Each sample is a radial ray.
// Intersect the ray with the spherical tip, retaining the nearest surface.
function rotaryStock(L,R,B,left,square,top,jaw,tail){
  const N=320,M=192,dx=L/N,da=2*Math.PI/M;
  const h=new Float32Array((N+1)*M),base=new Float32Array(M);
  for(let j=0;j<M;j++)base[j]=square?R/Math.max(Math.abs(Math.cos(j*da)),Math.abs(Math.sin(j*da))):R;
  const outer=square?R*Math.SQRT2:R;
  const warnings=new Set();
  function reset(){for(let i=0;i<=N;i++)h.set(base,i*M);warnings.clear()}
  reset();
  function sweep(m,from,to){
    if(!m.mode && m.X===m.x && m.A===m.a && m.Z>m.z)return; // pure withdrawal
    const steps=Math.max(1,Math.ceil(m.samples*(to-from)));
    for(let k=0;k<=steps;k++){
      const f=from+(to-from)*k/steps,x=m.x+f*(m.X-m.x)-left;
      const z=m.z+f*(m.Z-m.z)+top,a=(m.a+f*(m.A-m.a))*Math.PI/180;
      if(x-B<jaw||x+B>L-tail)warnings.add('Tool overlaps axial fixture zone');
      if(z>=outer)continue;
      if(!m.mode){warnings.add('Rapid below stock envelope');continue}
      if(z<=0){warnings.add('Centerline reached — removal incomplete');continue}
      const d=z+B,mid=Math.round(a/da),span=Math.ceil(Math.asin(B/d)/da)+1;
      const i0=Math.max(0,Math.ceil((x-B)/dx)),i1=Math.min(N,Math.floor((x+B)/dx));
      for(let j=mid-span;j<=mid+span;j++){
        const t=j*da-a,along=d*Math.cos(t),b2=B*B-(d*Math.sin(t))**2;
        if(b2<0||along<=0)continue;
        const col=(j%M+M)%M;
        for(let i=i0;i<=i1;i++){
          const disc=b2-(i*dx-x)**2,index=i*M+col;
          if(disc>=0)h[index]=Math.min(h[index],along-Math.sqrt(disc));
        }
      }
    }
  }
  return {L,R,B,left,top,jaw,tail,outer,N,M,dx,da,h,base,reset,sweep,warnings};
}
const map=el('map'),W=map.width,H=map.height;
const pixels=ctx.createImageData(W,H),rgb=new Uint32Array(pixels.data.buffer),depth=new Float32Array(W*H);
let yaw=.38,pitch=.34,zoom=1,px=0,py=0,pan=false,stock,done=0;
function render(x,z,angle){
  const {L,R,B,left,top,jaw,tail,N,M,h,base,da,dx,outer}=stock;
  const scale=zoom*Math.min(940/(L+76),330/(2*Math.max(26,outer+5)));
  const cy=Math.cos(yaw),sy=Math.sin(yaw),cp=Math.cos(pitch),sp=Math.sin(pitch);
  const a=angle*Math.PI/180;
  depth.fill(-Infinity);rgb.fill(0xff271a09);
  function project(u,v,w){
    const q=u*sy-v*cy;
    return [W/2+px+scale*(u*cy+v*sy),H*.54+py+scale*(q*sp-w*cp),q*cp+w*sp];
  }
  // Flat-shaded triangles with a depth buffer, also works with GPU disabled.
  function tri(p,q,r,color){
    const ux=q[0]-p[0],uy=q[1]-p[1],uz=(q[2]-p[2])*scale;
    const vx=r[0]-p[0],vy=r[1]-p[1],vz=(r[2]-p[2])*scale;
    const det=ux*vy-uy*vx;
    if(Math.abs(det)<.0001)return;
    const nx=uy*vz-uz*vy,ny=uz*vx-ux*vz;
    const light=Math.max(.23,.43+Math.sign(det)*(.22*nx+.48*ny+.41*det)/Math.sqrt(nx*nx+ny*ny+det*det));
    const shade=0xff000000|(Math.min(255,color[2]*light)<<16)|(Math.min(255,color[1]*light)<<8)|Math.min(255,color[0]*light);
    const xmin=Math.max(0,Math.ceil(Math.min(p[0],q[0],r[0]))),xmax=Math.min(W-1,Math.max(p[0],q[0],r[0]));
    const ymin=Math.max(0,Math.ceil(Math.min(p[1],q[1],r[1]))),ymax=Math.min(H-1,Math.max(p[1],q[1],r[1]));
    for(let j=ymin;j<=ymax;j++)for(let i=xmin;i<=xmax;i++){
      const du=i-p[0],dv=j-p[1],s=(du*vy-dv*vx)/det,t=(dv*ux-du*uy)/det;
      if(s<-.00001||t<-.00001||s+t>1.00001)continue;
      const d=p[2]+(s*uz+t*vz)/scale,k=j*W+i;
      if(d>depth[k]){depth[k]=d;rgb[k]=shade}
    }
  }
  function quad(p,q,r,s,color){tri(p,q,r,color);tri(p,r,s,color)}
  const steel=[159,186,204],dark=[79,111,135],silver=[210,234,247],wood=[239,168,91],cut=[255,216,150],end=[199,133,72],mint=[61,220,192];
  const sin=[],cos=[];
  for(let j=0;j<M;j++){sin.push(Math.sin(j*da-a));cos.push(Math.cos(a-j*da))}
  let prev;
  for(let i=0;i<=N;i++){
    const u=i*dx-L/2,row=[];
    for(let j=0;j<M;j++){
      const rad=h[i*M+j];row.push(project(u,rad*sin[j],rad*cos[j]));
    }
    const center=project(u,0,0);
    for(let j=0;j<M;j++){
      const k=(j+1)%M;
      if(i===0||i===N)tri(center,row[j],row[k],end);
      if(i)quad(prev[j],row[j],row[k],prev[k],h[i*M+j]<base[j]-.03?cut:wood);
    }
    prev=row;
  }
  function lathe(profile,vertical=false){
    let last;
    for(const [u,r,color] of profile){
      const row=[];
      for(let j=0;j<=64;j++){
        const theta=j*Math.PI/32+(vertical?0:a),v=r*Math.sin(theta),w=r*Math.cos(theta);
        row.push(vertical?project(x-left-L/2,v,u):project(u,v,w));
        if(last&&j)quad(last[j-1],row[j-1],row[j],last[j],color);
      }
      last=row;
    }
  }
  const l=-L/2-6,r=L/2-tail;
  lathe([[l-22,0],[l-22,24,dark],[l-19,25,steel],[l-5,25,dark],[l-4,25,mint],[l,25,steel],[l,0,dark]]);
  for(let i=0;i<4;i++){
    const ang=-a+i*Math.PI/2;
    function jawPt(u,v,w){return project(u,v*Math.sin(ang)+w*Math.cos(ang),v*Math.cos(ang)-w*Math.sin(ang))}
    const corners=[];
    for(const u of [l,l+6+jaw])for(const v of [R,Math.max(23,R+5)])for(const w of [-3,3])corners.push(jawPt(u,v,w));
    for(const face of [[0,1,3,2],[4,5,7,6],[0,1,5,4],[2,3,7,6],[0,2,6,4],[1,3,7,5]])quad(...face.map(k=>corners[k]),steel);
  }
  lathe([[r,0],[r+14,9,silver],[r+17,9,dark],[r+17,14,steel],[r+23,14,dark],[r+24,14,mint],[r+32,14,steel],[r+32,0,dark]]);
  const profile=[];
  for(let j=0;j<=12;j++){const t=j*Math.PI/24;profile.push([z+top+B*(1-Math.cos(t)),B*Math.sin(t),silver])}
  const root=z+top+B;
  profile.push([root+12,B,silver],[root+13,B,mint],[root+19,B,steel],[root+19,6,dark],[root+23,8,steel],[root+40,8,dark]);
  lathe(profile,true);
  ctx.putImageData(pixels,0,0);
  ctx.font='16px system-ui';ctx.fillStyle='#97c4d6';
  ctx.fillText((el('shape').value)+'   '+(2*R)+' × '+L+' mm    /    Ball Ø'+2*B,20,28);
  ctx.fillText('A  '+angle.toFixed(1)+'°',20,H-18);
}
function configure(){
  stop();stock=null;
  const [L,R0,B0,left,jaw,tail]=['len','dia','bit','left','jaw','tail'].map(id=>el(id).valueAsNumber);
  const R=R0/2,B=B0/2;
  if(![L,R,B,left,jaw,tail].every(Number.isFinite)||L<1||L>1000||R<.5||R>100||B<.05||B>R||jaw<0||tail<0||jaw+tail>=L){
    showError(Error('Check dimensions, tool and fixture overlaps.'));return;
  }
  stock=rotaryStock(L,R,B,left,el('shape').value==='Square',+el('zero').value*R,jaw,tail);
  let cost=0;
  for(const m of moves){
    const dist=Math.abs(m.X-m.x)+Math.abs(m.A-m.a)*Math.PI/180*stock.outer+Math.abs(m.Z-m.z);
    m.samples=Math.max(1,Math.ceil(dist/Math.min(.18,B/3)));
    cost+=m.samples;
    m.duration=Math.max(12,Math.min(5000,dist*(m.mode?32:10)));
  }
  if(cost>600000||cost*(1+B/stock.dx)*(1+B/(stock.da*R))>90000000){
    stock=null;showError(Error('Too many samples for this browser preview.'));return;
  }
  el('body').hidden=false;done=0;seek(0);
}
function prepare(text){
  moves=[];stock=null;
  try{
    moves=rotaryParse(text);
    slider.max=moves.length;configure();
  }catch(e){showError(e)}
}
function draw(){
  if(!stock)return;
  if(pos<done){stock.reset();done=0}
  while(done<pos){
    const i=Math.floor(done),to=Math.min(i+1,pos);
    stock.sweep(moves[i],done-i,to-i);done=to;
  }
  const k=Math.min(moves.length-1,Math.floor(pos)),f=pos-k,m=moves[k];
  const x=m.x+(m.X-m.x)*f,z=m.z+(m.Z-m.z)*f,a=m.a+(m.A-m.a)*f;
  render(x,z,a);slider.value=pos;
  const phase=pos===moves.length?'End':!m.mode?(m.A!==m.a?'Index':'Rapid'):m.A!==m.a?'Rotary feed':'Linear feed';
  el('state').textContent='Line '+m.line+' · '+phase+' · X '+x.toFixed(2)+' · Z '+z.toFixed(2)+' · A '+a.toFixed(1)+'°';
  el('warn').textContent=[...stock.warnings].join(' · ');
}
function seek(t){stop();pos=Math.max(0,Math.min(t,moves.length));draw()}
function tick(now){
  let budget=Math.min(now-last,150)*Number(el('speed').value);last=now;
  while(budget>0&&pos<moves.length){
    const i=Math.floor(pos),duration=moves[i].duration;
    const next=Math.min(i+1,pos+budget/duration);
    budget-=(next-pos)*duration;pos=next;
    if(next<i+1)break;
  }
  if(pos>=moves.length)stop();else frame=requestAnimationFrame(tick);
  draw();
}
play.onclick=()=>{if(frame)return stop();if(pos===moves.length)pos=0;last=performance.now();frame=requestAnimationFrame(tick)};
slider.oninput=()=>seek(+slider.value);el('prev').onclick=()=>seek(Math.ceil(pos)-1);
el('next').onclick=()=>seek(Math.floor(pos)+1);el('start').onclick=()=>seek(0);
el('end').onclick=()=>seek(moves.length);
el('settings').onchange=()=>{if(moves.length)configure()};
el('close').onclick=()=>dialog.close();
el('home').onclick=()=>{yaw=.38;pitch=.34;zoom=1;px=py=0;draw()};
el('pan').onclick=()=>{pan=!pan;el('pan').textContent=pan?'Pan: on':'Pan: off'};
function magnify(k){zoom=Math.max(.4,Math.min(4,zoom*k));draw()}
el('in').onclick=()=>magnify(1.2);el('out').onclick=()=>magnify(1/1.2);
map.onwheel=e=>{e.preventDefault();magnify(e.deltaY<0?1.1:1/1.1)};
let drag;
map.onpointerdown=e=>{map.setPointerCapture(e.pointerId);drag=[e.clientX,e.clientY]};
map.onlostpointercapture=()=>{drag=null};
map.onpointermove=e=>{
  if(!drag)return;
  const dx=e.clientX-drag[0],dy=e.clientY-drag[1];drag=[e.clientX,e.clientY];
  if(pan||e.shiftKey){px+=dx*W/map.clientWidth;py+=dy*W/map.clientWidth}
  else{yaw+=dx*.009;pitch=Math.max(-1.55,Math.min(1.55,pitch+dy*.009))}
  draw();
};
document.getElementById('rot-demo').onclick=()=>{
  const program=['G21 G90','G0 X16 Y0 Z17.7 A0'];
  for(let i=0;i<12;i++)program.push('G0 A'+30*i,'G0 X16','G1 Z11.7','G1 X84','G0 Z17.7');
  program.push('G0 X8','G1 Z11.7','G1 A690','G0 Z17.7','G0 X92','G1 Z11.7','G1 A1050','G0 Z17.7');
  el('settings').querySelectorAll('input').forEach(e=>e.value=e.defaultValue);
  el('shape').selectedIndex=el('zero').selectedIndex=0;
  el('name').textContent='R2 handle demo · 12 flutes and two rings · local only';
  dialog.showModal();prepare(program.join('\n'));
};
dialog.onclose=()=>{stop();request?.abort()};
document.getElementById('rotary-job').onclick=async()=>{
  const file=selected();if(!file||busy)return;
  moves=[];stock=null;
  const ctl=request=new AbortController();
  el('name').textContent=file.value;el('body').hidden=true;el('state').textContent='Reading SD file…';dialog.showModal();
  try{
    const r=await fetch('/jobs/download?'+new URLSearchParams({name:file.value}),{cache:'no-store',signal:ctl.signal});
    if(!r.ok)throw Error('SD file unavailable. Check panel status.');
    if(+r.headers.get('content-length')>2097152){ctl.abort();throw Error('Preview limit is 2 MiB.')}
    const text=await r.text();
    if(!ctl.signal.aborted&&file===selected()&&!busy)prepare(text);
    else if(!ctl.signal.aborted)throw Error('Selection or panel status changed.');
  }catch(e){if(request===ctl&&dialog.open)showError(e)}
};
})();
</script>
)rotary"
