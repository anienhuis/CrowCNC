R"options(
<style>
#panel-options details{border-top:1px solid #49616d;padding:.75rem 0}
#panel-options summary{font-weight:650;cursor:pointer}
#panel-options form{border:none;padding:.75rem 0;display:grid;gap:.75rem}
#panel-options fieldset{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(13rem,100%),1fr));gap:.75rem;border:0;padding:0;margin:0;min-width:0}
#panel-options label{display:flex;flex-direction:column;gap:.35rem;font-size:.9rem;color:#cad9e3;min-width:0}
#panel-options input,#panel-options select{min-width:0;width:100%;max-width:100%;font:inherit}
#panel-options label:has([type=checkbox]){flex-direction:row;align-items:center}
#panel-options input[type=checkbox]{width:1.25rem;height:1.25rem;accent-color:#77dfca}
#panel-options .actions{margin-top:.25rem}
#panel-options output{display:block;color:#9eead8;white-space:normal}
#panel-options small{display:block;margin:.45rem 0;color:#bdcbd4}
</style>
<script>
(()=>{
const root=document.getElementById('panel-options'),groups=document.getElementById('pref-groups');
const reload=document.getElementById('pref-load'),msg=document.getElementById('pref-msg');
const bool='switch',label='text',macro='file',integer=(min,max)=>({min,max,step:1}),decimal=(min,max)=>({min,max,step:'any'});
const sections=[
 ['general','General','Axis, rotation and spindle display changes require a restart. Showing A does not enable hardware. Startup selection is fixed on the GRBL build.',[
 ['selection','Show machine selection',bool,true],['folders','Folders on top',bool,false],['rotate','Rotate display 180°',bool,false],
 ['spindle','Spindle overrides',bool],['frame','Draw Frame feed (mm/min)',[250,500,750,1000,1250,1500,1750,2000]],
 ...['x','y','z','a'].map(k=>[k,'Show '+k.toUpperCase()+' axis',bool,k!=='a'])]],
 ['power','Power','Times in seconds. Zero disables a timer. Deep sleep is stored but inactive on the GRBL build to keep the network available.',[
 ['enabled','Power management',bool,true],['normal','Normal brightness (%)',[25,50,75,100],100],['dim','Dim brightness (%)',[5,10,25,50],25],
 ['delay','Dim after',[0,15,30,45,60,90,120,300],30],['sleep','Screen off after',[0,60,120,300,600,900,1800,3600],300],
 ['deep','Deep sleep after',[0,300,600,900,1800,3600,5400],900]]],
 ['jog','Jog and joystick','Steps in mm or degrees. Feeds per minute. Enter positive comma-separated step lists up to 90° for A and 10,000 for XYZ. The A jog feed is limited by GRBL $113.',[
 ...['xy','z','a'].flatMap((k,i)=>[[k+'Step',k.toUpperCase()+' default step',decimal(.1,i===2?90:i?100:500),i?1:10],
 [k+'Feed',k.toUpperCase()+' feed',integer(i?50:100,i?5000:10000),i?1000:3000],
 [k+'Max',k.toUpperCase()+' joystick maximum',integer(i?50:100,i?10000:15000),i?3000:8000],
 [k+'List',k.toUpperCase()+' steps (max '+(i===1?5:6)+')',label]]),['timeout','Pad timeout (s)',[20,30]]]],
 ['probe','Probe','Touchscreen defaults only. The Control tab retains its own operating limits. Saving does not start probing.',[
 ['feed','Probe feed (mm/min)',integer(10,5000),100],['distance','Max distance (mm)',integer(1,500),10],
 ['retract','Retract (mm)',integer(0,100),2],['thickness','Plate thickness (mm)',decimal(0,100),0]]],
 ['wcs','Work coordinates','Labels and locks only. Saving does not move the machine or change offsets.',Array.from({length:6},(_,i)=>
 [['label'+i,'G'+(54+i)+' name',label,''],['lock'+i,'Lock G'+(54+i),bool,false]]).flat()],
 ['macros','Macro buttons','Assign Macro- files on Display SD. To remove a button, clear the name and file. Reload the dashboard after uploading new files.',
 Array.from({length:9},(_,i)=>[['title'+i,'Button '+(i+1),label],['file'+i,'SD macro',macro],['color'+i,'Color index',[0,1,2,3,4,5,6,7]]]).flat()]
];
const endpoint='/jobs/preferences';
let revision='',saving=false;
async function request(params){
 const response=await fetch(endpoint,params?{method:'POST',headers:{'X-CrowPanel-Action':'1'},body:new URLSearchParams(params)}:{cache:'no-store'});
 if(!response.ok)throw Error(await response.text()||'Panel unavailable');
 return params?response.text():response.json();
}
function node(parent,tag,text){
 const n=document.createElement(tag);if(text!==undefined)n.textContent=text;parent.append(n);return n;
}
function formFor([key,title,hint,fields],values){
 const block=node(groups,'details');node(block,'summary',title);node(block,'small',hint);
 const form=node(block,'form'),grid=node(form,'fieldset'),controls={};
 for(const [k,caption,type] of fields){
   const l=node(grid,'label',caption),v=values[k];
   const select=Array.isArray(type)||type===macro;
   const input=controls[k]=node(l,select?'select':'input');
   if(select){
     const choices=type===macro?['',...[...document.querySelectorAll('#file-list input')].map(e=>e.value).filter(f=>/^Macro-.+\.(nc|tap|gcode)$/.test(f))]:[...type];
     if(!choices.includes(v))choices.push(v);
     for(const opt of choices)input.add(new Option(opt===''?'Unassigned':String(opt),opt));
   }else if(type===bool){input.type='checkbox';l.prepend(input)}
   else if(type===label){input.type='text';input.maxLength=k.endsWith('List')?63:31}
   else{input.type='number';Object.assign(input,type);input.required=true}
   if(type===bool)input.checked=v;else input.value=v;
 }
 const actions=node(form,'div');actions.className='actions';
 const save=node(actions,'button','Save '+title);save.type='submit';
 if(fields.some(f=>f.length===4)){
   const reset=node(actions,'button','Reset defaults');reset.type='button';
   reset.onclick=()=>{for(const [k,,type,d] of fields)if(d!==undefined){
     if(type===bool)controls[k].checked=d;else controls[k].value=d;
   }out.textContent='Defaults loaded. Save to apply.'};
 }
 const out=node(form,'output');
 form.onsubmit=async e=>{
   e.preventDefault();if(saving||!revision)return;
   const next={};
   for(const [k,,type] of fields){
     const field=controls[k];
     next[k]=type===bool?field.checked:type===label||type===macro?field.value:Number(field.value);
   }
   if(JSON.stringify(next)===JSON.stringify(Object.fromEntries(fields.map(([k])=>[k,values[k]])))){out.textContent='No changes.';return}
   if(!confirm('Save '+title+' to the touchscreen profile? Restart the panel before editing touchscreen forms.'))return;
   saving=true;save.disabled=true;out.textContent='Saving…';
   try{
     const result=await request({group:key,revision,values:JSON.stringify(next)});
     const after=await request();
     for(const [k] of fields){
       const v=after[key][k];
       if(v!==next[k] && !(typeof v==='number'&&Math.abs(v-next[k])<.0001))throw Error('Readback differs for '+k+'. Reload settings.');
     }
     revision=after.revision;Object.assign(values,after[key]);out.textContent=result;
   }catch(e){out.textContent=e.message}finally{saving=false;save.disabled=false}
 };
}
async function load(){
 if(saving)return;
 groups.replaceChildren();revision='';reload.disabled=true;msg.textContent='Reading touchscreen settings…';
 try{
   const data=await request();revision=data.revision;
   for(const section of sections)formFor(section,data[section[0]]);
   msg.textContent='Machine profile '+(data.slot+1)+' · Changes are saved per section.';
 }catch(e){msg.textContent=e.message}finally{reload.disabled=false}
}
reload.onclick=load;
for(const b of root.querySelectorAll('[data-panel-tool]'))b.onclick=async()=>{
 if(saving)return;
 const group=b.dataset.panelTool;
 if(group==='clear'?prompt('Erase FluidTouch settings and restart? Type CLEAR to continue.')!=='CLEAR':
 !confirm(group==='export'?'Replace the settings backup on Display SD?':'Restart the panel now?'))return;
 const out=document.getElementById('tool-feedback');
 saving=true;out.textContent='Working…';
 try{out.textContent=await request({group,confirm:group})}catch(e){out.textContent=e.message}
 finally{saving=false}
};
const settings=document.getElementById('settings');
function check(){if(!settings.hidden&&!revision&&!reload.disabled)load()}
new MutationObserver(check).observe(settings,{attributes:true,attributeFilter:['hidden']});check();
})();
</script>
)options"