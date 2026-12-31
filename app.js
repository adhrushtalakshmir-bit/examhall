const $ = s => document.querySelector(s);
const esc = v => String(v ?? '').replace(/[&<>"']/g, c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
let data, page = 'Overview', submitModal, toastTimer;
const pages = ['Overview','Students','Venue & halls','Allocate seats','Seat map','Student lookup','Attendance','History','Sessions','Seating charts'];
const paths = [
 'M3 3h7v7H3z M14 3h7v7h-7z M3 14h7v7H3z M14 14h7v7h-7z',
 'M16 21v-2a4 4 0 0 0-4-4H8a4 4 0 0 0-4 4v2 M14 7a4 4 0 1 1-8 0 4 4 0 0 1 8 0 M18 8a4 4 0 0 1 0 8 M20 21v-2',
 'M3 21h18 M5 21V7l7-4 7 4v14 M9 10h1 M14 10h1 M9 14h1 M14 14h1',
 'M4 7h14l-4-4 M20 17H6l4 4 M18 7l-4 4 M6 17l4-4',
 'M4 5h16v14H4z M4 10h16 M10 5v14 M15 5v14',
 'M16 16l5 5 M17 10a7 7 0 1 1-14 0 7 7 0 0 1 14 0',
 'M5 4h14v17H5z M8 12l3 3 5-7',
 'M3 12a9 9 0 1 0 3-7 M3 3v5h5 M12 7v5l4 2',
 'M4 6h16v14H4z M4 10h16 M8 3v5 M16 3v5',
 'M6 3h9l4 4v14H6z M14 3v5h5 M9 12h7 M9 16h7'
];
function toast(message, error=false) {
 const t=$('#toast');t.textContent=message;t.className='show'+(error?' error':'');
 clearTimeout(toastTimer);toastTimer=setTimeout(()=>t.className='',4000);
}
async function request(action, fields={}) {
 try {
  const response=await fetch('/api',action?{method:'POST',body:new URLSearchParams({action,...fields})}:{});
  if(!response.ok)throw Error('The backend could not be reached.');
  data=await response.json();render();
  if(data.error){toast(data.error,true);return false;}
  return true;
 } catch(e){$('#status').textContent='Disconnected';toast(e.message,true);return false;}
}
async function act(action,fields={},message='Changes saved.') {
 if(await request(action,fields)){toast(message);return true;}return false;
}
function go(p){page=p;render();}
function button(text,fn,cls=''){return `<button class="${cls}" onclick="${fn}">${text}</button>`;}
function title(t,sub){return `<h1>${t}</h1><p class="subtitle">${sub}</p>`;}
function empty(t){return `<p class="empty">${t}</p>`;}
function field(label,name,value='',type='text',extra=''){
 return `<label class="field">${label}<input name="${name}" type="${type}" value="${esc(value)}" ${extra}></label>`;
}
function modal(title,body,callback){
 $('#modalTitle').textContent=title;$('#modalBody').innerHTML=body;submitModal=callback;
 $('#modalForm button[type="submit"]').textContent='Save';$('#dialog').showModal();
}
$('#close').onclick=$('#cancel').onclick=()=>$('#dialog').close();
$('#modalForm').onsubmit=async e=>{
 e.preventDefault();const values=Object.fromEntries(new FormData(e.currentTarget));
 if(await submitModal(values))$('#dialog').close();
};
function studentForm(i=-1){
 const s=data.students[i]||{};
 modal(i<0?'Register student':'Edit student',
 field('USN / roll number','usn',s.usn,'text','required maxlength="47"')+
 field('Student name','name',s.name,'text','required maxlength="79"')+
 field('Department','department',s.department,'text','maxlength="63"'),
 v=>act('student',{...v,...(i>=0?{id:i}:{})},'Student saved.'));
}
function csvForm(){
 modal('Import students from CSV',
 `<p class="note">Use a UTF-8 CSV with the columns USN / roll, Name and Department. Existing or repeated USNs are skipped.</p>
 <label class="field">CSV file<input id="csvFile" type="file" accept=".csv,text/csv" required></label>
 <p class="muted">Maximum file size 2 MB. New students join the waiting queue until allocation.</p>
 <p><button type="button" onclick="downloadTemplate()">Download CSV template</button></p>
 <p id="csvError" role="alert" class="csv-error"></p>`,async()=>{
  const file=$('#csvFile').files[0],error=$('#csvError'),submit=$('#modalForm button[type="submit"]');
  error.textContent='';
  if(!file||!file.name.toLowerCase().endsWith('.csv')){error.textContent='Choose a .csv file.';return false;}
  if(file.size>2*1024*1024){error.textContent='CSV must be 2 MB or smaller.';return false;}
  submit.disabled=true;submit.textContent='Importing…';
  try{
   const r=await fetch('/import',{method:'POST',headers:{'Content-Type':'text/csv; charset=utf-8'},body:file});
   if(!r.ok)throw Error('Import failed. Check the file size and try again.');
   const result=await r.json();if(result.error)throw Error(result.error);
   data=result;render();toast(`Imported ${result.importAdded} student(s). Skipped ${result.importSkipped} duplicate(s).`);return true;
  }catch(e){error.textContent=e.message;return false;}
  finally{submit.disabled=false;submit.textContent='Import CSV';}
 });
 $('#modalForm button[type="submit"]').textContent='Import CSV';
}
function downloadTemplate(){
 const blob=new Blob(['\uFEFFUSN / roll,Name,Department\r\n'],{type:'text/csv;charset=utf-8'});
 const url=URL.createObjectURL(blob),a=document.createElement('a');
 a.href=url;a.download='students-template.csv';document.body.appendChild(a);a.click();a.remove();
 setTimeout(()=>URL.revokeObjectURL(url),1000);
}
function venueForm(i=-1){
 modal(i<0?'Add venue':'Edit venue',field('Venue name','name',data.venues[i]||'','text','required maxlength="63"'),
 v=>act('venue',{...v,...(i>=0?{id:i}:{})}));
}
function hallForm(i=-1,v=-1){
 if(!data.venues.length){toast('Add a venue first.',true);return;}
 const h=data.halls[i]||{};
 const options=data.venues.map((n,k)=>`<option value="${k}" ${k===(h.venue??v)?'selected':''}>${esc(n)}</option>`).join('');
 modal(i<0?'Add hall':'Edit hall',
 `<label class="field">Venue<select name="venue">${options}</select></label>`+
 field('Hall name','name',h.name,'text','required maxlength="63"')+
 field('Rows','rows',h.rows||1,'number','required min="1" max="512"')+
 field('Seats per row','cols',h.cols||1,'number','required min="1" max="512"')+
 (i>=0?'<p class="note">Changing dimensions moves assigned students to the queue and resets blocked seats in this hall.</p>':''),
 vals=>act('hall',{...vals,...(i>=0?{id:i}:{})}));
}
function removeItem(type,i){
 if(confirm('Remove this '+type+'?'))act('delete'+type[0].toUpperCase()+type.slice(1),{id:i},'Removed.');
}
function pairForm(){
 modal('Add restricted pair',field('First USN','a','','text','required')+field('Second USN','b','','text','required'),
 v=>act('pair',v,'Restricted pair added. Conflicting seats have been released for reassignment.'));
}
function sessionForm(){
 modal('Create examination session',field('Session name','name','','text','required maxlength="79"'),
 v=>act('session',v,'New session created.'));
}
function locationOf(s){
 const h=data.halls[s.hall];if(!h||s.seat<0)return s.absent?'Absent':s.queue?'Waiting':'Unallocated';
 return `${esc(data.venues[h.venue])} / ${esc(h.name)} · R${Math.floor(s.seat/h.cols)+1} S${s.seat%h.cols+1}`;
}
function seatGrid(h,hi,interactive=false){
 return `<div class="cells" style="grid-template-columns:repeat(${h.cols},minmax(32px,1fr))">`+
 h.cells.map((v,c)=>{
  const cls=v===-2?'blocked':v>=0?'occupied':'';
  const label=v===-2?'×':'S'+(c%h.cols+1);
  const desc='Row '+(Math.floor(c/h.cols)+1)+', seat '+(c%h.cols+1)+' · '+(v===-2?'Blocked':v>=0?data.students[v]?.usn:'Vacant');
  return interactive?`<button class="cell ${cls}" title="${esc(desc)}" onclick="toggleBlock(${hi},${c})">${label}</button>`:
   `<span class="cell ${cls}" title="${esc(desc)}">${label}</span>`;
 }).join('')+'</div>';
}
function toggleBlock(h,c){if(confirm('Toggle this seat’s availability? An occupied seat will be reassigned through the queue.'))act('block',{hall:h,seat:c},'Seat availability updated.');}
function overview(){
 let cells=data.halls.flatMap(h=>h.cells),occupied=cells.filter(v=>v>=0).length,vacant=cells.filter(v=>v===-1).length;
 const stats=[['Registered',data.students.length,'R','#e0ecff','#285cb6'],['Allocated',occupied,'A','#ddf5ef','#117b69'],
 ['Pending',data.students.filter(s=>s.queue&&!s.absent).length,'P','#fff0d7','#9a5c12'],['Vacant seats',vacant,'V','#e9e5ff','#614cb5']];
 const venues=data.venues.map((v,vi)=>`<div class="venue"><h3>${esc(v)}</h3>`+
 data.halls.map((h,i)=>h.venue===vi?`<div class="halltitle">${esc(h.name)} · ${h.cells.filter(c=>c>=0).length} / ${h.cells.filter(c=>c!==-2).length} occupied</div>${seatGrid(h,i)}`:'').join('')+'</div>').join('');
 return title('Examination dashboard','Monitor registration, seat allocation and hall occupancy.')+
 `<div class="stats">${stats.map(([l,n,b,bg,fg])=>`<div class="stat"><div class="caption"><span class="badge" style="background:${bg};color:${fg}">${b}</span>${l}</div><b>${n}</b></div>`).join('')}</div>
 <div class="dashboard"><section class="card"><div class="cardhead"><h2>Live seat map</h2><div class="legend"><span><i style="background:#20aa91"></i>Occupied</span><span><i style="background:#dce5ed"></i>Vacant</span></div></div>
 ${venues?`<div class="venues">${venues}</div>`:empty('Add venues and halls to start your seating layout.')}</section>
 <section class="card"><h2>Quick actions</h2><div class="actions">
 ${button('Register student','studentForm()')}${button('Allocate seats',"go('Allocate seats')",'primary')}
 ${button('Look up student',"go('Student lookup')")}${button('Manage session',"go('Sessions')")}
 ${!data.venues.length&&!data.students.length?button('Load example data','loadExample()'):''}</div>
 <h3>Recent activity</h3>${data.events.slice(0,5).map(e=>`<div class="activity">${esc(e.message)}<small>${esc(e.time)}</small></div>`).join('')||empty('No activity yet.')}</section></div>`;
}
function loadExample(){if(confirm('Load example venues, students and an allocation into this empty session?'))act('demo',{},'Example data loaded.');}
function table(headers,rows){return `<div class="tablewrap"><table><thead><tr>${headers.map(x=>`<th>${x}</th>`).join('')}</tr></thead><tbody>${rows.join('')||`<tr><td colspan="${headers.length}">${empty('No records yet.')}</td></tr>`}</tbody></table></div>`;}
function students(){
 return title('Students','Manage student records and their examination identifiers.')+
 `<section class="card"><div class="toolbar"><h2>Registered students</h2><div class="row">${button('Download template','downloadTemplate()')}${button('Import CSV','csvForm()')}${button('+ Register student','studentForm()','primary')}</div></div>`+
 table(['USN / roll','Name','Department','Seat','Actions'],data.students.map((s,i)=>`<tr><td>${esc(s.usn)}</td><td>${esc(s.name)}</td><td>${esc(s.department)}</td><td>${locationOf(s)}</td><td><div class="row">${button('Edit',`studentForm(${i})`)}${button('Remove',`removeItem('student',${i})`,'danger')}</div></td></tr>`))+'</section>';
}
function layout(){
 return title('Venue & hall management','Configure the seating layout for the current examination session.')+
 `<div class="split"><section class="card"><div class="toolbar"><h2>Seating layout</h2>${button('+ Add venue','venueForm()','primary')}</div><div class="stack">`+
 (data.venues.map((v,i)=>`<div class="venue"><div class="toolbar"><h3>${esc(v)}</h3><div class="row">${button('Edit',`venueForm(${i})`)}${button('Remove',`removeItem('venue',${i})`,'danger')}</div></div>`+
 data.halls.map((h,k)=>h.venue===i?`<div class="activity"><div class="toolbar"><span><b>${esc(h.name)}</b><br><small>${h.rows} × ${h.cols} seats</small></span><div class="row">${button('Edit',`hallForm(${k})`)}${button('Remove',`removeItem('hall',${k})`,'danger')}</div></div></div>`:'').join('')+
 button('+ Add hall',`hallForm(-1,${i})`)+'</div>').join('')||empty('Add your first venue.'))+
 `</div></section><section class="card"><h2>Layout controls</h2><p class="note">Venues, halls and seat grids are configurable. Use Seat map to block or unblock individual seats.</p>${button('Open seat map',"go('Seat map')")}</section></div>`;
}
function allocation(){
 const queue=data.students.filter(s=>s.queue&&!s.absent).sort((a,b)=>a.queue-b.queue);
 const seated=data.students.filter(s=>s.hall>=0).length;
 return title('Seat allocation','Generate a new seating plan or process the waiting queue.')+
 `<div class="stack"><section class="card"><h2>Allocation controls</h2>
 <p class="note">Every run excludes each student’s most recent seat. Consecutive roll numbers and restricted pairs cannot occupy neighbouring seats, including diagonals. Students stay in the queue when no valid seat is available.</p>
 <label class="check"><input type="checkbox" id="balance" ${data.balance?'checked':''} onchange="act('options',{balance:this.checked?1:0})"> Balance occupancy across halls</label>
 <div class="row">${button('Preview seating plan',"act('preview',{},'Preview generated. Current seats are unchanged.')",'primary')}${button('Run new allocation','runAllocation()')}${button('Process waiting queue',"act('queue',{},'Waiting queue processed.')")}</div>
 ${data.preview?previewPanel():''}
 </section><section class="card"><h2>Allocation summary</h2><p class="subtitle">${seated} seated · ${queue.length} waiting · ${data.students.filter(s=>s.absent).length} absent</p>
 ${table(['Queue position','USN / roll','Student'],queue.map((s,i)=>`<tr><td>${i+1}</td><td>${esc(s.usn)}</td><td>${esc(s.name)}</td></tr>`))}
 </section><section class="card"><div class="toolbar"><h2>Restricted pairs</h2>${button('+ Add pair','pairForm()','primary')}</div>
 ${table(['First USN','Second USN','Action'],data.pairs.map((p,i)=>`<tr><td>${esc(p[0])}</td><td>${esc(p[1])}</td><td>${button('Remove',`removeItem('pair',${i})`,'danger')}</td></tr>`))}
 <p class="muted">New restrictions are applied to the current plan immediately.</p></section></div>`;
}
function runAllocation(){
 if(confirm('Generate a new plan? Current seats will be released and students will receive different valid seats where possible.'))act('allocate',{},'New allocation completed. Check the waiting queue for unseated students.');
}
function previewPanel(){
 const plan=data.preview,placed=plan.filter(p=>p.hall>=0).length;
 const changed=plan.filter((p,i)=>p.hall!==data.students[i].hall||p.seat!==data.students[i].seat).length;
 return `<section class="card"><div class="cardhead"><h2>Proposed seating plan</h2><span class="pill warn">Not applied</span></div>
 <p class="subtitle">${placed} seated · ${plan.filter(p=>p.queue).length} waiting · ${changed} changed assignments</p>
 <div class="row">${button('Apply this plan',"applyPlan()",'primary')}${button('Discard preview',"act('discardPreview',{},'Preview discarded.')")}</div>
 ${data.halls.map((h,hi)=>`<h3 class="halltitle">${esc(data.venues[h.venue])} / ${esc(h.name)}</h3>`+
 table(['Seat','USN / roll','Student'],plan.map((p,i)=>({p,i})).filter(x=>x.p.hall===hi).sort((a,b)=>a.p.seat-b.p.seat).map(({p,i})=>
 `<tr><td>R${Math.floor(p.seat/h.cols)+1} S${p.seat%h.cols+1}</td><td>${esc(data.students[i].usn)}</td><td>${esc(data.students[i].name)}</td></tr>`))).join('')}
 </section>`;
}
function applyPlan(){if(confirm('Apply this proposed seating plan? Current assignments will be replaced.'))act('applyPreview',{},'Seating plan applied.');}
function mapPage(){
 return title('Live seat map','Inspect seating grids and manage unavailable seats.')+
 `<div class="stack">`+(data.halls.map((h,i)=>`<section class="card"><div class="cardhead"><h2>${esc(data.venues[h.venue])} / ${esc(h.name)}</h2>
 <span class="pill">${h.rows} rows · ${h.cols} seats per row</span></div>${seatGrid(h,i,true)}
 <p class="muted" style="margin-top:10px">Select a seat to block or unblock it. Hover to see its current occupant.</p></section>`).join('')||`<section class="card">${empty('Add a hall to display its seats.')}${button('Manage venues',"go('Venue & halls')")}</section>`)+'</div>';
}
function lookup(){
 return title('Student lookup','Find a student’s current seating location.')+
 `<section class="card"><form id="lookupForm" class="row"><input name="usn" placeholder="Enter USN / roll number" required><button class="primary">Find student</button></form><div id="lookupResult"></div></section>`;
}
async function lookupResult(e){
 e.preventDefault();const q=new FormData(e.currentTarget).get('usn').trim();
 try{
  const r=await fetch('/api',{method:'POST',body:new URLSearchParams({action:'lookup',usn:q})});
  if(!r.ok)throw Error('Lookup failed.');
  const result=await r.json();data=result;const s=data.students[result.lookupIndex];
  $('#lookupResult').innerHTML=s?`<div class="note"><b>${esc(s.name)} · ${esc(s.usn)}</b><br>Seat: ${locationOf(s)}</div>`:'<p class="empty">No matching student found.</p>';
 }catch(err){toast(err.message,true);}
}
function attendance(){
 return title('Attendance report','Marking a student absent releases their seat and immediately processes the waiting queue.')+
 `<section class="card">${table(['USN / roll','Student','Seat','Status','Action'],data.students.map((s,i)=>`<tr><td>${esc(s.usn)}</td><td>${esc(s.name)}</td><td>${locationOf(s)}</td>
 <td><span class="pill ${s.absent?'warn':'good'}">${s.absent?'Absent':s.hall>=0?'Present':'Waiting'}</span></td>
 <td>${button(s.absent?'Mark present':'Mark absent',`attendanceChange(${i},${s.absent?0:1})`)}</td></tr>`))}</section>`;
}
function attendanceChange(i,absent){
 if(absent&&data.students[i].hall<0&&!data.students[i].queue)return;
 act('attendance',{id:i,absent},absent?'Attendance updated. Available seats offered to the queue.':'Attendance updated.');
}
function historyPage(){
 return title('Session history','Review recorded changes and allocation events.')+
 `<section class="card">${table(['Time','Event'],data.events.map(e=>`<tr><td>${esc(e.time)}</td><td>${esc(e.message)}</td></tr>`))}</section>`;
}
function sessions(){
 return title('Examination sessions','Create a separate session or switch between saved sessions.')+
 `<section class="card"><div class="toolbar"><h2>Saved sessions</h2>${button('+ New session','sessionForm()','primary')}</div>
 ${table(['Session','Status','Action'],data.sessions.map((n,i)=>`<tr><td>${esc(n)}</td><td>${i===data.active?'<span class="pill good">Active</span>':'Saved'}</td>
 <td>${i===data.active?'—':button('Open',`switchSession(${i})`)}</td></tr>`))}</section>`;
}
let chartHall=-1,chartVacant=true;
function seatingCharts(){
 if(chartHall>=data.halls.length)chartHall=-1;
 const halls=data.halls.map((h,i)=>({h,i})).filter(x=>chartHall<0||x.i===chartHall);
 const options='<option value="-1">All halls</option>'+data.halls.map((h,i)=>
 `<option value="${i}" ${chartHall===i?'selected':''}>${esc(data.venues[h.venue])} / ${esc(h.name)}</option>`).join('');
 const charts=halls.map(({h})=>{
  const cells=h.cells.map((v,c)=>({v,c})).filter(x=>chartVacant||x.v>=0);
  const roster=()=>table(['Row','Seat','USN / roll','Student','Department'],cells.map(({v,c})=>{
   const s=data.students[v];return `<tr><td>${Math.floor(c/h.cols)+1}</td><td>${c%h.cols+1}</td><td>${s?esc(s.usn):v===-2?'Blocked':'Vacant'}</td><td>${s?esc(s.name):'—'}</td><td>${s?esc(s.department):'—'}</td></tr>`;
  }));
  const grid=`<div class="chart-grid" style="grid-template-columns:repeat(${h.cols},minmax(0,1fr))">`+
   h.cells.map((v,c)=>{const s=data.students[v];return `<div class="chart-seat ${v<0?'chart-empty':''}"><small>R${Math.floor(c/h.cols)+1} · S${c%h.cols+1}</small>
   ${s?`<b>${esc(s.usn)}</b><span>${esc(s.name)}</span><small>${esc(s.department)}</small>`:v===-2?'Blocked':chartVacant?'Vacant':'—'}</div>`;}).join('')+'</div>';
  return `<section class="card chart-sheet"><div class="chart-heading"><h2>${esc(data.venues[h.venue])} / ${esc(h.name)}</h2>
   <p class="muted">${esc(data.name)} · ${h.cells.filter(v=>v>=0).length} allocated</p></div>${h.cols>8||!chartVacant?roster():grid}</section>`;
 }).join('');
 return title('Seating charts','Print the current committed seating plan by hall, or save it as a PDF using the print dialog.')+
 `<div class="card chart-controls"><div class="row"><label>Hall <select onchange="chartHall=Number(this.value);render()">${options}</select></label>
 <label class="check"><input type="checkbox" ${chartVacant?'checked':''} onchange="chartVacant=this.checked;render()"> Include vacant and blocked seats</label>
 ${button('Print / Save PDF','printCharts()','primary')}</div></div><div class="stack">${charts||empty('No halls to print yet.')}</div>`;
}
function printCharts(){window.print();}
function switchSession(i){act('switch',{id:i},'Session opened.');}
function render(){
 if(!data)return;
 $('#nav').innerHTML=pages.map((p,i)=>`<button class="${page===p?'active':''}" data-page="${esc(p)}"><svg class="navicon" viewBox="0 0 24 24" aria-hidden="true"><path d="${paths[i]}"/></svg>${p}</button>`).join('');
 $('#nav').querySelectorAll('button').forEach(b=>b.onclick=()=>go(b.dataset.page));
 $('#crumb').textContent='Workspace / '+page;$('#status').textContent=data.name;
 const views={'Overview':overview,'Students':students,'Venue & halls':layout,'Allocate seats':allocation,'Seat map':mapPage,'Student lookup':lookup,'Attendance':attendance,'History':historyPage,'Sessions':sessions,'Seating charts':seatingCharts};
 $('#main').innerHTML=views[page]();
 if($('#lookupForm'))$('#lookupForm').onsubmit=lookupResult;
}
request();
