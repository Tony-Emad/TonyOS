#pragma once
// The web control panel: one self-contained page (no internet needed), served
// at / by shell/web. It talks to the /api routes listed in web.h and listens on
// /ws for live updates (falls back to polling in the simulator).

static const char WEB_PAGE[] = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>TonyOS</title>
<style>
:root{--bg:#f2f3f7;--card:#fff;--text:#1b1c20;--dim:#5d6170;--line:#dfe1e8;--accent:#3f6fd8;--on:#fff;--bad:#c0392b}
@media (prefers-color-scheme:dark){:root{--bg:#111316;--card:#1c1e23;--text:#e6e7ec;--dim:#9aa0ad;--line:#2c2f36;--accent:#8fb0ff;--on:#0d1a3a;--bad:#ff8a80}}
*{box-sizing:border-box}body{margin:0;font:15px/1.45 system-ui,-apple-system,Roboto,sans-serif;background:var(--bg);color:var(--text)}
header{display:flex;align-items:center;gap:12px;padding:14px 16px;position:sticky;top:0;background:var(--bg);z-index:2}
header h1{font-size:20px;margin:0;flex:1}#live{font-size:12px;color:var(--dim)}
nav{display:flex;gap:6px;overflow-x:auto;padding:0 16px 10px;position:sticky;top:52px;background:var(--bg);z-index:2}
nav button{border:0;border-radius:20px;padding:8px 14px;background:var(--card);color:var(--text);font:inherit;white-space:nowrap;cursor:pointer}
nav button.on{background:var(--accent);color:var(--on)}
main{max-width:760px;margin:0 auto;padding:0 16px 40px}
section{display:none}section.on{display:block}
.card{background:var(--card);border-radius:18px;padding:16px;margin:0 0 12px}
.card h2{font-size:13px;text-transform:uppercase;letter-spacing:.05em;color:var(--accent);margin:0 0 10px}
.row{display:flex;align-items:center;justify-content:space-between;gap:12px;padding:8px 0;border-top:1px solid var(--line)}
.row:first-of-type{border-top:0}.row span:first-child{color:var(--dim)}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:12px}
.big{font-size:26px;font-weight:600}
input,select,textarea{font:inherit;padding:9px 11px;border-radius:10px;border:1px solid var(--line);background:var(--bg);color:var(--text);width:100%}
input[type=range]{padding:0}input[type=checkbox]{width:auto}
label{display:block;margin:10px 0 4px;color:var(--dim);font-size:13px}
.btn{border:0;border-radius:20px;padding:9px 16px;background:var(--accent);color:var(--on);font:inherit;cursor:pointer}
.btn.alt{background:var(--line);color:var(--text)}.btn.bad{background:var(--bad);color:#fff}
.btns{display:flex;gap:8px;flex-wrap:wrap;margin-top:12px}
.msg{margin-top:8px;color:var(--dim);font-size:13px;min-height:1em}
.list{list-style:none;margin:0;padding:0}.list li{display:flex;gap:10px;align-items:center;padding:9px 0;border-top:1px solid var(--line)}
.list li:first-child{border-top:0}.list .grow{flex:1;min-width:0;overflow:hidden;text-overflow:ellipsis}
.small{font-size:12px;color:var(--dim)}pre{white-space:pre-wrap;font-size:12px;margin:0;max-height:420px;overflow:auto}
canvas{max-width:160px;border-radius:12px}
</style></head><body>
<header><h1>TonyOS</h1><span id="live">connecting...</span></header>
<div id="lock" class="card" style="display:none"><h2>Set a password first</h2><p>The web panel stays locked until it has a password,
 so nobody else on this Wi-Fi can use it. On the device: <b>Settings &gt; Network &gt; Web panel &gt; Password</b>, then reload this page.</p></div>
<nav id="tabs"></nav>
<main>
<section id="home">
 <div class="grid">
  <div class="card"><h2>Device</h2><div class="big" id="d-ver"></div><div class="small" id="d-plat"></div></div>
  <div class="card"><h2>Wi-Fi</h2><div class="big" id="d-ssid"></div><div class="small" id="d-ip"></div></div>
 </div>
 <div class="card"><h2>Details</h2><div id="d-rows"></div></div>
 <div class="card"><h2>Notifications</h2><ul class="list" id="n-list"></ul>
  <div class="btns"><button class="btn alt" onclick="post('/api/notifications/clear').then(loadNotes)">Clear all</button></div></div>
</section>
<section id="control">
 <div class="card"><h2>Screen</h2>
  <label>Brightness <span id="v-brightness"></span></label><input type="range" min="5" max="100" id="s-brightness">
  <label>Theme</label><select id="s-theme"><option value="0">Light</option><option value="1">Dark</option><option value="2">Auto (dark at night)</option></select>
  <label>Accent color</label><select id="s-accent"><option value="0">1</option><option value="1">2</option><option value="2">3</option><option value="3">4</option><option value="4">5</option><option value="5">6</option></select>
  <label>Text size</label><select id="s-font_size"><option value="0">Small</option><option value="1">Normal</option><option value="2">Large</option></select>
  <label>Screen timeout</label><select id="s-timeout"><option value="15">15 s</option><option value="30">30 s</option><option value="60">1 min</option><option value="300">5 min</option><option value="0">Never</option></select>
  <label>Rotation</label><select id="s-rotation"><option>0</option><option>90</option><option>180</option><option>270</option></select>
 </div>
 <div class="card"><h2>More</h2>
  <div class="row"><span>Do Not Disturb</span><input type="checkbox" id="s-dnd"></div>
  <div class="row"><span>24-hour clock</span><input type="checkbox" id="s-h24"></div>
  <div class="row"><span>Bluetooth</span><input type="checkbox" id="s-bt"></div>
  <div class="row"><span>Check for updates at startup</span><input type="checkbox" id="s-auto_update"></div>
 </div>
 <div class="card"><h2>Remote</h2><div class="btns">
  <button class="btn alt" onclick="cmd('home')">Home</button><button class="btn alt" onclick="cmd('back')">Back</button>
  <button class="btn alt" onclick="cmd('lock')">Lock</button><button class="btn alt" onclick="cmd('wake')">Wake screen</button><button class="btn alt" onclick="cmd('perf')">Performance test (10 s)</button></div>
  <div class="msg" id="c-msg"></div></div>
</section>
<section id="notify">
 <div class="card"><h2>Send a notification</h2>
  <label>Title</label><input id="nt-title" maxlength="80" placeholder="Hello">
  <label>Text</label><textarea id="nt-body" rows="3" maxlength="400"></textarea>
  <label>App name</label><input id="nt-app" maxlength="24" placeholder="Remote">
  <label>Icon</label><select id="nt-icon"></select>
  <div class="btns"><button class="btn" onclick="sendNote()">Send</button></div><div class="msg" id="nt-msg"></div></div>
 <div class="card"><h2>From scripts</h2><pre id="nt-curl"></pre></div>
</section>
<section id="apps"><div class="card"><h2>Apps</h2><ul class="list" id="a-list"></ul></div></section>
<section id="files">
 <div class="card"><h2>Files</h2>
  <div class="btns" style="margin-top:0"><select id="f-root" style="width:auto"><option value="sd">SD card</option><option value="flash">Internal storage</option></select>
  <button class="btn alt" onclick="fUp()">Up</button><button class="btn alt" onclick="document.getElementById('f-file').click()">Upload here</button>
  <input type="file" id="f-file" hidden multiple></div>
  <div class="small" id="f-path" style="margin-top:8px"></div><ul class="list" id="f-list"></ul><div class="msg" id="f-msg"></div></div>
 <div class="card"><h2>Quotes &amp; words (SD card)</h2><p class="small">One per line: text &mdash; author (or word &mdash; meaning). Lines starting with # are skipped. Empty or missing: the built-in lists.</p>
  <select id="q-which" onchange="loadQuotes()" style="width:auto"><option value="quotes">Quotes</option><option value="words">Words</option></select>
  <textarea id="q-text" rows="10" style="margin-top:8px"></textarea>
  <div class="btns"><button class="btn" onclick="saveQuotes()">Save</button><button class="btn alt" onclick="loadQuotes()">Reload</button></div><div class="msg" id="q-msg"></div></div>
</section>
<section id="media">
 <div class="card"><h2>Wallpaper</h2><p class="small">Any picture: it's cropped to the 480 x 480 screen here in the browser.</p>
  <input type="file" accept="image/*" id="w-file"><canvas id="w-prev" width="480" height="480" hidden></canvas>
  <div class="btns"><button class="btn" onclick="sendImage('w-prev','/api/wallpaper','w-msg')">Set as wallpaper</button>
  <button class="btn alt" onclick="post('/api/wallpaper/remove').then(()=>say('w-msg','Removed'))">Remove photo wallpaper</button></div><div class="msg" id="w-msg"></div></div>
 <div class="card"><h2>Photos (SD card)</h2><input type="file" accept="image/*" id="p-file" multiple>
  <div class="msg" id="p-msg"></div><ul class="list" id="p-list"></ul></div>
</section>
<section id="system">
 <div class="card"><h2>Firmware update</h2><p class="small">Upload firmware.bin.gz (or .bin) from a TonyOS build. The device checks it before installing and keeps the current version if it fails.</p>
  <input type="file" id="u-file" accept=".bin,.gz"><div class="btns"><button class="btn" onclick="sendUpdate()">Install</button></div><div class="msg" id="u-msg"></div></div>
 <div class="card"><h2>Updates from GitHub</h2><p class="small">Only needed when the updates are in a private repo: a fine-grained token with read-only
  <b>Contents</b> access to that one repo. It's kept on the device and never written to SD backups.</p>
  <div class="small" id="o-state"></div>
  <label>GitHub token</label><input id="o-token" type="password" autocomplete="off" placeholder="github_pat_...">
  <label>Manifest URL (empty = ota/ota.json in the repo)</label><input id="o-url" placeholder="https://.../ota.json">
  <div class="btns"><button class="btn alt" onclick="saveOta()">Save</button><button class="btn alt" onclick="postJSON('/api/ota',{token:''}).then(loadOta)">Remove token</button>
  <button class="btn" onclick="post('/api/ota/install').then(r=>say('o-msg',r.ok?'Checking... watch the device screen.':r.error))">Check and install</button></div><div class="msg" id="o-msg"></div></div>
 <div class="card"><h2>Logs</h2><pre id="logs"></pre><div class="btns"><button class="btn alt" onclick="loadLogs()">Refresh</button></div></div>
 <div class="card"><h2>Power</h2><div class="btns"><button class="btn bad" onclick="if(confirm('Restart TonyOS?'))post('/api/restart')">Restart</button></div></div>
</section>
</main>
<script>
const $=id=>document.getElementById(id);
const TABS=[['home','Dashboard'],['control','Control'],['notify','Notify'],['apps','Apps'],['files','Files'],['media','Wallpaper & photos'],['system','System']];
const ICONS=['notifications','mail','chat','alarm','warning','info','home','event','calendar','delivery','music','phone','weather','light','thermostat','water','cloud','update','campaign','check','timer','code','lock','flag','web'];
let status={},fRoot='sd',fPath='';
function say(id,t){$(id).textContent=t}
// X-TonyOS: proves the request comes from this page (other sites can't send it)
async function api(path,opt){opt=opt||{};opt.headers=Object.assign({'X-TonyOS':'1'},opt.headers||{});
 const r=await fetch(path,opt);let j={};try{j=await r.json()}catch(e){}
 if(r.status==403&&String(j.error||'').startsWith('set a web panel password'))$('lock').style.display='';
 if(!r.ok&&j.ok===undefined)j={ok:false,error:'HTTP '+r.status};return j}
function post(path,body,type){return api(path,{method:'POST',body:body,headers:type?{'Content-Type':type}:{}})}
function postJSON(path,o){return post(path,JSON.stringify(o),'application/json')}
function esc(s){return String(s).replace(/[&<>"]/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]))}
function size(n){return n>1048576?(n/1048576).toFixed(1)+' MB':n>1024?(n/1024).toFixed(0)+' KB':n+' B'}
function show(t){for(const [id] of TABS){$(id).classList.toggle('on',id==t);$('t-'+id).classList.toggle('on',id==t)}
 try{localStorage.tab=t}catch(e){}
 if(t=='apps')loadApps();if(t=='files'){loadFiles();loadQuotes()}if(t=='media')loadPhotos();if(t=='system'){loadLogs();loadOta()}}
$('tabs').innerHTML=TABS.map(([id,n])=>`<button id="t-${id}" onclick="show('${id}')">${n}</button>`).join('');
$('nt-icon').innerHTML=ICONS.map(i=>`<option>${i}</option>`).join('');

async function loadStatus(){
 const s=await api('/api/status');if(!s.version)return;status=s;
 say('d-ver','TonyOS '+s.version);say('d-plat',s.platform+' - up '+Math.floor(s.uptime/3600)+' h '+Math.floor(s.uptime%3600/60)+' min');
 say('d-ssid',s.wifi.connected?s.wifi.ssid:'Offline');say('d-ip',s.wifi.ip?s.wifi.ip+'  -  '+s.hostname:'');
 
 const m=s.memory,st=s.storage,rows=[['Signal',s.wifi.connected?s.wifi.rssi+' dBm':'-'],['MAC',s.wifi.mac||'-'],
  ['Internal RAM free',m.internal_total?size(m.internal_free)+' of '+size(m.internal_total):'-'],
  ['PSRAM free',m.psram_total?size(m.psram_free)+' of '+size(m.psram_total):'-'],
  ['Internal RAM lowest since boot',m.internal_min_free?size(m.internal_min_free):'-'],
  ['Flash used',size(st.flash_used)+' of '+size(st.flash_total)],['SD card',st.sd?size(st.sd_used)+' of '+size(st.sd_total):'Not inserted'],
  ['Do Not Disturb',s.dnd?'On':'Off']];
 $('d-rows').innerHTML=rows.map(r=>`<div class="row"><span>${r[0]}</span><span>${esc(r[1])}</span></div>`).join('');
 for(const [k,v] of Object.entries(s.settings)){const e=$('s-'+k);if(!e||document.activeElement==e)continue;
  if(e.type=='checkbox')e.checked=!!v;else e.value=v;if(k=='brightness')say('v-brightness',v+'%')}
}
async function loadNotes(){
 const l=await api('/api/notifications');if(!Array.isArray(l))return;
 $('n-list').innerHTML=l.length?l.map(n=>`<li><div class="grow"><b>${esc(n.title)}</b> <span class="small">${esc(n.app)}</span><div class="small">${esc(n.body)}</div></div>
 <button class="btn alt" onclick="post('/api/notifications/dismiss?id=${n.id}').then(loadNotes)">Dismiss</button></li>`).join(''):'<li class="small">No notifications</li>'}
for(const k of ['brightness','theme','accent','font_size','timeout','rotation','dnd','h24','bt','auto_update']){
 const e=$('s-'+k);e.addEventListener(k=='brightness'?'input':'change',()=>{
  const v=e.type=='checkbox'?(e.checked?1:0):+e.value;if(k=='brightness')say('v-brightness',v+'%');postJSON('/api/settings',{[k]:v})})}
async function cmd(c){const r=await postJSON('/api/command',{cmd:c});say('c-msg',r.ok?'Done':r.error)}
async function sendNote(){const r=await postJSON('/api/notify',{title:$('nt-title').value,body:$('nt-body').value,app:$('nt-app').value,icon:$('nt-icon').value});
 say('nt-msg',r.ok?'Sent':r.error);if(r.ok)loadNotes()}
$('nt-curl').textContent=`curl -X POST ${location.origin}/api/notify \\\n  -H "Authorization: Bearer <token from Settings > Web panel>" \\\n  -d '{"title":"Hello","body":"From a script","icon":"mail"}'`;

async function loadApps(){const l=await api('/api/apps');if(!Array.isArray(l))return;
 $('a-list').innerHTML=l.map(a=>{const q='/api/apps?name='+encodeURIComponent(a.name)+'&action=';
  const b=[];if(a.installed){b.push(`<button class="btn alt" onclick="postJSON('/api/command',{cmd:'open',app:'${esc(a.name)}'})">Open</button>`);
   if(a.running)b.push(`<button class="btn alt" onclick="post('${q}stop').then(loadApps)">Force stop</button>`);
   b.push(`<button class="btn alt" onclick="post('${q}${a.home?'unhome':'home'}').then(loadApps)">${a.home?'Remove from home':'Add to home'}</button>`);
   if(!a.system)b.push(`<button class="btn bad" onclick="if(confirm('Uninstall ${esc(a.name)}? Its data is deleted.'))post('${q}uninstall').then(loadApps)">Uninstall</button>`)}
  else b.push(`<button class="btn" onclick="post('${q}install').then(loadApps)">Install</button>`);
  return `<li><div class="grow"><b>${esc(a.name)}</b><div class="small">${a.installed?(a.running?'Running':a.system?'System app':'Installed'):'Uninstalled'}</div></div><div class="btns" style="margin:0">${b.join('')}</div></li>`}).join('')}

function fq(p){return 'root='+fRoot+'&path='+encodeURIComponent(p)}
async function loadFiles(){fRoot=$('f-root').value;say('f-path',(fRoot=='sd'?'SD card':'Internal storage')+' / '+fPath);
 const r=await api('/api/files?'+fq(fPath));if(!r.ok){$('f-list').innerHTML='';say('f-msg',r.error);return}say('f-msg','');
 $('f-list').innerHTML=r.files.length?r.files.map(f=>{const p=(fPath?fPath+'/':'')+f.name;
  return f.dir?`<li><div class="grow">&#128193; <a href="#" onclick="fPath='${esc(p)}';loadFiles();return false">${esc(f.name)}</a></div>
   <button class="btn alt" onclick="fDel('${esc(p)}')">Delete</button></li>`
  :`<li><div class="grow">${esc(f.name)} <span class="small">${size(f.size)}</span></div><a class="btn alt" href="/api/file?${fq(p)}" download="${esc(f.name)}">Download</a>
   <button class="btn alt" onclick="fDel('${esc(p)}')">Delete</button></li>`}).join(''):'<li class="small">Empty folder</li>'}
function fUp(){fPath=fPath.includes('/')?fPath.slice(0,fPath.lastIndexOf('/')):'';loadFiles()}
function qPath(){return 'root=sd&path='+encodeURIComponent('TonyOS/'+$('q-which').value+'.txt')}
async function loadQuotes(){say('q-msg','');const r=await fetch('/api/file?'+qPath(),{headers:{'X-TonyOS':'1'}});
 if(r.ok){$('q-text').value=await r.text();return}$('q-text').value='';
 let j={};try{j=await r.json()}catch(e){}say('q-msg',r.status==404?'No file yet: the built-in list is used. Type your own and Save.':(j.error||'HTTP '+r.status))}
async function saveQuotes(){const r=await post('/api/file?'+qPath(),$('q-text').value,'text/plain');say('q-msg',r.ok?'Saved. Open Quotes or lock the screen to see it.':r.error)}
async function fDel(p){if(!confirm('Delete '+p+'?'))return;const r=await post('/api/file/delete?'+fq(p));say('f-msg',r.ok?'Deleted':r.error);loadFiles()}
$('f-root').onchange=()=>{fPath='';loadFiles()};
$('f-file').onchange=async e=>{for(const f of e.target.files){say('f-msg','Uploading '+f.name+'...');
 const r=await post('/api/file?'+fq((fPath?fPath+'/':'')+f.name),f);if(!r.ok){say('f-msg',r.error);return}}say('f-msg','Uploaded');e.target.value='';loadFiles()};

// Pictures: crop to fill 480x480, then RGB565 little-endian, the screen's own format
function drawTo(file,canvas){return new Promise((ok,bad)=>{const img=new Image();img.onload=()=>{const c=$(canvas),x=c.getContext('2d'),
 s=Math.max(480/img.width,480/img.height),w=img.width*s,h=img.height*s;x.drawImage(img,(480-w)/2,(480-h)/2,w,h);c.hidden=false;URL.revokeObjectURL(img.src);ok()};
 img.onerror=bad;img.src=URL.createObjectURL(file)})}
function rgb565(canvas){const d=$(canvas).getContext('2d').getImageData(0,0,480,480).data,out=new Uint8Array(480*480*2);
 for(let i=0,j=0;i<d.length;i+=4,j+=2){const v=((d[i]&0xF8)<<8)|((d[i+1]&0xFC)<<3)|(d[i+2]>>3);out[j]=v&255;out[j+1]=v>>8}return out}
$('w-file').onchange=e=>{if(e.target.files[0])drawTo(e.target.files[0],'w-prev')};
async function sendImage(canvas,path,msg){if($(canvas).hidden){say(msg,'Choose a picture first');return}say(msg,'Sending...');
 const r=await post(path,rgb565(canvas),'application/octet-stream');say(msg,r.ok?'Done':r.error);return r}
let pCanvas=document.createElement('canvas');pCanvas.width=pCanvas.height=480;pCanvas.id='p-canvas';pCanvas.hidden=true;document.body.appendChild(pCanvas);
$('p-file').onchange=async e=>{for(const f of e.target.files){await drawTo(f,'p-canvas');const r=await sendImage('p-canvas','/api/photos','p-msg');if(!r.ok)break}
 $('p-canvas').hidden=true;e.target.value='';loadPhotos()};
async function loadPhotos(){const r=await api('/api/photos');if(!r.ok)return;if(!r.sd){$('p-list').innerHTML='<li class="small">Insert an SD card to add photos.</li>';return}
 $('p-list').innerHTML=r.photos.length?r.photos.map(n=>`<li><div class="grow">${esc(n)}</div><button class="btn alt" onclick="post('/api/photos/remove?name=${encodeURIComponent(n)}').then(loadPhotos)">Delete</button></li>`).join(''):'<li class="small">No photos yet</li>'}

async function sendUpdate(){const f=$('u-file').files[0];if(!f){say('u-msg','Choose a firmware file');return}say('u-msg','Uploading '+size(f.size)+'...');
 const r=await post('/api/update',f,'application/octet-stream');say('u-msg',r.ok?'Installing '+r.version+'. The device restarts when it is done.':r.error)}
async function loadOta(){const r=await api('/api/ota');if(!r.ok)return;say('o-state','Running '+r.version+'. Token: '+(r.has_token?'set':'not set')+'. Manifest: '+r.manifest);
 if(document.activeElement!=$('o-url'))$('o-url').value=r.url}
async function saveOta(){const o={url:$('o-url').value.trim()};if($('o-token').value)o.token=$('o-token').value.trim();
 const r=await postJSON('/api/ota',o);say('o-msg',r.ok?'Saved':r.error);$('o-token').value='';loadOta()}
async function loadLogs(){const l=await api('/api/logs');if(Array.isArray(l)){$('logs').textContent=l.join('\n');$('logs').scrollTop=1e9}}

// Live updates: WebSocket on the board, polling otherwise
let poll=null;
function startPoll(){if(poll)return;say('live','updating every 3 s');poll=setInterval(()=>{loadStatus();loadNotes()},3000)}
function connect(){let ws;try{ws=new WebSocket((location.protocol=='https:'?'wss://':'ws://')+location.host+'/ws')}catch(e){startPoll();return}
 let opened=false;ws.onopen=()=>{opened=true;say('live','live');if(poll){clearInterval(poll);poll=null}};
 ws.onmessage=e=>{let m={};try{m=JSON.parse(e.data)}catch(x){}if(m.event=='notifications')loadNotes();else loadStatus()};
 ws.onclose=()=>{startPoll();if(opened)setTimeout(connect,5000)}}
let t='home';try{t=localStorage.tab||'home'}catch(e){}show(TABS.some(x=>x[0]==t)?t:'home');loadStatus();loadNotes();connect();
</script></body></html>)HTML";
