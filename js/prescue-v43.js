/* PRESCUE_LOG_ONLY_V2 — Offline file analysis */
(() => {
  'use strict';
  const el = id => document.getElementById(id);
  const format = (n,d=1) => Number.isFinite(n) ? n.toLocaleString('id-ID',{minimumFractionDigits:d,maximumFractionDigits:d}) : '—';
  const str = x => x == null ? '—' : String(x);
  const finite = x => x !== '' && x != null && Number.isFinite(Number(x)) ? Number(x) : null;
  const state = {runs:[],selected:null,mode:'empty',session:'',preset:'120/80',fileName:'',manualOverrides:{}};
  const storageKey=()=>`prescue-v43-omron:${state.session}`;
  function storageGet(){try{return JSON.parse(localStorage.getItem(storageKey())||'{}')}catch{return {}}}
  function storageSet(o){try{localStorage.setItem(storageKey(),JSON.stringify(o));return true}catch{return false}}
  function set(id,text){const e=el(id);if(e)e.textContent=String(text)}
  function show(message,warning=false){const e=el('v43Notice');e.textContent=message;e.classList.toggle('v43-warning',warning)}
  function runKey(r){return String(r.id)}
  function readStored(r){const x=state.manualOverrides[runKey(r)]||storageGet()[runKey(r)]||{};return {
    omron_sys:x.omron_sys!==undefined?x.omron_sys:r.omron_sys,
    omron_dia:x.omron_dia!==undefined?x.omron_dia:r.omron_dia,
    omron_bpm:x.omron_bpm!==undefined?x.omron_bpm:r.omron_bpm
  }}
  function isComplete(r){const x=readStored(r);return Number.isFinite(x.omron_sys)&&Number.isFinite(x.omron_dia)}
  function isTarget(r){const x=readStored(r);return isComplete(r)&&Math.abs(x.omron_sys-r.set_sys)<=5&&Math.abs(x.omron_dia-r.set_dia)<=5}
  function newRun(sys,dia,hr,runs){const run={id:runs.length+1,name:'N',mode:'N',set_sys:sys,set_dia:dia,preset:`${sys}/${dia}`,hr_target:hr,completed:false,phase:'BERJALAN',samples:[],amplitudes:[],pulses:[],esp_sys:null,esp_dia:null,esp_map:null,esp_hr:null,omron_sys:null,omron_dia:null,omron_bpm:null,elapsed_seconds:null,last_pressure:null,pulse_count:null,amp_max:null,deflation_rate:null};runs.push(run);return run}
  function parseLog(text){
    const runs=[];let run=null;
    const lines=text.split(/\r?\n/);
    for (const raw of lines){
      const line=raw.trim();if(!line)continue;
      let m=line.match(/^# TARGET diinginkan SYS\/DIA=(\d{2,3})\/(\d{2,3})/);
      if(m){if(run&&!run.completed)run.phase='DATA TIDAK LENGKAP';run=newRun(+m[1],+m[2],75,runs);continue}
      if(!run)continue;
      if(line.startsWith('# Mode denyut selesai')){run.completed=true;run.phase='SELESAI';continue}
      m=line.match(/^# SET (\d{2,3})\/(\d{2,3}) HR (\d+), amplop ([\d.]+)\/([\d.]+), koreksi (ON|OFF)/);
      if(m && +m[1]===run.set_sys && +m[2]===run.set_dia){run.hr_target=+m[3];run.amp_sys=+m[4];run.amp_dia=+m[5];run.correction_enabled=m[6]==='ON';continue}
      if(line[0]==='#')continue;
      const c=line.split(',');const type=c[0];
      if(type==='Z'&&c.length>=3){const ms=finite(c[1]);if(ms===null||ms<0)continue;for(let i=2;i<c.length;i++){const pressure=finite(c[i]);if(pressure===null)continue;const t=Math.round((ms+(i-2)*10))/1000;run.samples.push({elapsed_seconds:t,pressure_mmHg:pressure,phase:'N'});run.last_pressure=pressure;run.elapsed_seconds=t;}continue}
      if(type==='N'&&c.length===6){const p=finite(c[2]);const t=finite(c[1]);if(p!==null&&t!==null){run.last_pressure=p;run.elapsed_seconds=Math.max(run.elapsed_seconds||0,t)}continue}
      if(type==='DP'&&c.length===9){const v=c.slice(1).map(finite);if(v.every(x=>x!==null))run.pulses.push({seconds:v[0],pressure_mmHg:v[1],target_amp:v[2],pump_ms:v[3],predicted_amp:v[4],table_min:v[5],table_max:v[6],flags:v[7]});continue}
      if(type==='A'&&c.length===5){const v=c.slice(1).map(finite);if(v.every(x=>x!==null))run.amplitudes.push({seconds:v[0],pressure_mmHg:v[1],amplitude_mmHg:v[2],deflation_phase:v[3]});continue}
      if(type==='H'&&c.length>=11){run.esp_sys=finite(c[4]);run.esp_dia=finite(c[5]);run.esp_map=finite(c[6]);run.esp_hr=finite(c[7]);run.pulse_count=finite(c[8]);run.deflation_rate=finite(c[9]);run.amp_max=finite(c[10]);continue}
      if(type==='Y'&&c.length>=3){run.omron_sys=finite(c[1]);run.omron_dia=finite(c[2]);continue}
    }
    return runs;
  }
  function downsample(rows,limit=1000){if(rows.length<=limit)return rows;const step=Math.ceil(rows.length/(limit/2));const result=[];for(let i=0;i<rows.length;i+=step){const part=rows.slice(i,i+step);const min=part.reduce((a,b)=>b.pressure_mmHg<a.pressure_mmHg?b:a,part[0]);const max=part.reduce((a,b)=>b.pressure_mmHg>a.pressure_mmHg?b:a,part[0]);if(min===max)result.push(min);else if(min.elapsed_seconds<max.elapsed_seconds)result.push(min,max);else result.push(max,min)}return result.slice(0,limit)}
  function plot(canvas,points,opt={}){
    if(!canvas)return;
    const {width:rw,height:rh}=canvas.getBoundingClientRect();const w=Math.max(250,rw||400),h=Math.max(150,rh||230);const ratio=Math.min(window.devicePixelRatio||1,2);
    canvas.width=Math.round(w*ratio);canvas.height=Math.round(h*ratio);const c=canvas.getContext('2d');c.scale(ratio,ratio);
    c.clearRect(0,0,w,h);c.fillStyle='#fffdf9';c.fillRect(0,0,w,h);
    const pad={l:42,r:12,t:13,b:28};const iw=w-pad.l-pad.r,ih=h-pad.t-pad.b;
    if(!points.length){c.fillStyle='#61727c';c.font='12px system-ui';c.textAlign='center';c.fillText('Belum ada data sensor',w/2,h/2);return}
    const valid=points.filter(p=>Number.isFinite(p.x)&&Number.isFinite(p.y));if(!valid.length)return;
    const x0=Math.min(0,...valid.map(p=>p.x)),x1=Math.max(1,...valid.map(p=>p.x));let y0=Math.min(...valid.map(p=>p.y)),y1=Math.max(...valid.map(p=>p.y));
    if(opt.zero){y0=Math.min(0,y0);y1=Math.max(1,y1)}else{const delta=Math.max(3,(y1-y0)*.1);y0=Math.floor((y0-delta)/5)*5;y1=Math.ceil((y1+delta)/5)*5}
    if(y1<=y0)y1=y0+1;
    const xp=x=>pad.l+(x-x0)/(x1-x0)*iw;const yp=y=>pad.t+(y1-y)/(y1-y0)*ih;
    c.strokeStyle='#e6ded5';c.lineWidth=1;c.fillStyle='#61727c';c.font='10px system-ui';
    for(let i=0;i<=4;i++){const y=pad.t+ih*i/4;c.beginPath();c.moveTo(pad.l,y);c.lineTo(w-pad.r,y);c.stroke();c.textAlign='right';c.fillText(format(y1-(y1-y0)*i/4,0),pad.l-6,y+3)}
    for(let i=0;i<=4;i++){const x=pad.l+iw*i/4;c.textAlign='center';c.fillText(format(x0+(x1-x0)*i/4,0)+' s',x,h-8)}
    c.beginPath();for(let i=0;i<valid.length;i++){const p=valid[i],x=xp(p.x),y=yp(p.y);i===0?c.moveTo(x,y):c.lineTo(x,y)}
    c.strokeStyle=opt.color||'#507593';c.lineWidth=2;c.lineJoin='round';c.stroke();
    if(valid.length<80){c.fillStyle=opt.color||'#507593';for(const p of valid){c.beginPath();c.arc(xp(p.x),yp(p.y),2,0,Math.PI*2);c.fill()}}
  }
  function render(){
    const r=state.runs.find(x=>x.id===state.selected)||state.runs.at(-1)||null;
    const source=state.runs.length?'ARSIP LOG':'BELUM ADA LOG';
    set('v43Source',source);
    set('connectionLabel',source);

    const pill=el('connectionPill');
    if(pill) pill.className='connection-pill '+(r?'is-demo':'is-error');

    set('v43Pressure',r?format(r.last_pressure,1):'—');
    set('v43PressureFoot',
      r?'Sampel terakhir pada log · bukan live':'Belum ada log');
    set('v43Target',r?r.preset:'—');set('v43Hr',r?format(r.hr_target,0):'—');set('v43PulseCount',r?`${r.pulse_count??r.amplitudes?.length??'—'} denyut tercatat`:'— denyut tercatat');
    set('v43Phase',r?str(r.phase):'—');set('v43Duration',r?`Durasi ${format(r.elapsed_seconds,1)} detik`:'Belum ada pengujian');
    set('v43RunLabel',r?`Run #${r.id} dari ${state.runs.length}`:'Belum ada run');
    set('v43SamplesLabel',r?`${r.samples_count??r.samples?.length??0} sampel`:'0 sampel');
    set('v43AmpLabel',r?`${r.amplitudes_count??r.amplitudes?.length??0} denyut`:'0 denyut');
    set('v43Diagnostics',r?`Kempis: ${format(r.deflation_rate,2)} mmHg/s · Amplitudo maks: ${format(r.amp_max,2)} mmHg · Pompa/katup: tidak dilaporkan sebagai telemetri status andal`:'Kempis: — · Amplitudo maksimum: — · Status aktuator tidak tersedia');
    set('v43ComparePreset',r?`${r.preset} mmHg`:'—');set('v43EspResult',r&&r.esp_sys!==null&&r.esp_dia!==null?`${format(r.esp_sys,1)} / ${format(r.esp_dia,1)} mmHg`:'Tidak tersedia / estimator gagal');
    const val=r?readStored(r):{omron_sys:null,omron_dia:null,omron_bpm:null};
    set('v43OmronResult',isComplete(r||{})?`${format(val.omron_sys,0)} / ${format(val.omron_dia,0)} mmHg`:'Belum diinput');
    if(r&&isComplete(r)){const ds=val.omron_sys-r.set_sys,dd=val.omron_dia-r.set_dia;set('v43ErrorResult',`${ds>0?'+':''}${format(ds,0)} / ${dd>0?'+':''}${format(dd,0)} mmHg`);set('v43EvalBadge',isTarget(r)?'Dalam target tekanan ±5':'Di luar target tekanan ±5');set('v43ResultFoot',`Galat individual terhadap preset; hasil nadi Omron: ${format(val.omron_bpm,0)} BPM${val.omron_bpm===null?' (belum dicatat)':''}. Bukan sertifikasi klinis.`)}
    else{set('v43ErrorResult','—');set('v43EvalBadge','Belum ada data Omron');set('v43ResultFoot','Catat pembacaan langsung layar tensimeter setelah run selesai.');}
    const inputs=[['v43OmronSys','omron_sys'],['v43OmronDia','omron_dia'],['v43OmronBpm','omron_bpm']];for(const [id,key] of inputs){el(id).value=val[key]??'';el(id).disabled=!r}
    el('v43SaveOmron').disabled=!r;
    set('v43TotalRuns',state.runs.length);set('v43RunsWithOmron',state.runs.filter(isComplete).length);set('v43MissingOmron',state.runs.filter(x=>!isComplete(x)).length);
    renderHistory();
    renderStats();
    renderLogQuality();

    document.querySelectorAll('[data-preset]').forEach(btn=>{
      btn.classList.toggle(
        'is-selected',
        !!r && btn.dataset.preset===r.preset
      );
    });

    set('v43PresetRun',
      r?`Run #${r.id} · ${r.preset}`:'Belum ada log');

    const samples=r?(r.samples||[]):[];
    const pressurePoints=downsample(samples).map(p=>({x:finite(p.elapsed_seconds),y:finite(p.pressure_mmHg)}));
    const ampPoints=r?(r.amplitudes||[]).map(p=>({x:finite(p.seconds),y:finite(p.amplitude_mmHg)})):[];
    plot(el('v43PressureChart'),pressurePoints);plot(el('v43AmpChart'),ampPoints,{zero:true,color:'#c58f91'});
  }
  function renderHistory(){const body=el('v43HistoryBody');body.replaceChildren();if(!state.runs.length){const row=body.insertRow();const cell=row.insertCell();cell.colSpan=5;cell.textContent='Belum ada pengujian. Impor file log V4.3.';return}
    for(const run of [...state.runs].reverse()){const vals=readStored(run);const has=isComplete(run);const tr=body.insertRow();tr.dataset.run=String(run.id);tr.classList.toggle('is-active',run.id===state.selected);let fields=[`#${run.id}`,run.preset,has?`${vals.omron_sys}/${vals.omron_dia}`:'—',has?`${(vals.omron_sys-run.set_sys)>0?'+':''}${vals.omron_sys-run.set_sys} / ${(vals.omron_dia-run.set_dia)>0?'+':''}${vals.omron_dia-run.set_dia}`:'—'];for(const x of fields){tr.insertCell().textContent=x}const td=tr.insertCell(),span=document.createElement('span');span.className='v43-status-small '+(has?(isTarget(run)?'ok':'bad'):'wait');span.textContent=has?(isTarget(run)?'Dalam target':'Di luar target'):'Butuh Omron';td.append(span);tr.addEventListener('click',()=>{state.selected=run.id;render()})}
  }
  const avg=a=>a.reduce((s,v)=>s+v,0)/a.length;
  const sd=a=>a.length>=2?Math.sqrt(a.reduce((s,v)=>s+(v-avg(a))**2,0)/(a.length-1)):null;
  function renderStats(){const body=el('v43StatsBody');body.replaceChildren();for(const p of ['120/80','150/100','90/60']){const runs=state.runs.filter(r=>r.preset===p&&isComplete(r));if(!runs.length)continue;const sys=runs.map(r=>readStored(r).omron_sys-r.set_sys),dia=runs.map(r=>readStored(r).omron_dia-r.set_dia);const tr=body.insertRow();[p,String(runs.length),`${format(avg(sys),1)} / ${format(avg(dia),1)} mmHg`,`${format(sd(sys),2)} / ${format(sd(dia),2)} mmHg`].forEach(x=>tr.insertCell().textContent=x)}if(!body.children.length){const tr=body.insertRow();const td=tr.insertCell();td.colSpan=4;td.textContent='Belum ada hasil Omron untuk dihitung.'}}
  function exportCSV(){const headers=['run','preset','hr_target','completed','esp_sys','esp_dia','esp_hr','omron_sys','omron_dia','omron_bpm','error_sys','error_dia','duration_seconds','source'];const lines=[headers.join(',')];for(const r of state.runs){const v=readStored(r);const record=[r.id,r.preset,r.hr_target,r.completed,r.esp_sys,r.esp_dia,r.esp_hr,v.omron_sys,v.omron_dia,v.omron_bpm,isComplete(r)?v.omron_sys-r.set_sys:null,isComplete(r)?v.omron_dia-r.set_dia:null,r.elapsed_seconds,state.mode];lines.push(record.map(x=>x===null||x===undefined?'':`"${String(x).replaceAll('"','""')}"`).join(','))}const data=new Blob(['\uFEFF'+lines.join('\r\n')],{type:'text/csv;charset=utf-8'});const url=URL.createObjectURL(data);const a=document.createElement('a');a.href=url;a.download='PRESCUE_V43_hasil_pengujian.csv';document.body.append(a);a.click();a.remove();setTimeout(()=>URL.revokeObjectURL(url),1000);show('CSV hasil pengujian berhasil dibuat dari data yang tampil. Simpan untuk arsip tim.')}

  function renderLogQuality(){
    const runs=state.runs;
    const withSamples=runs.filter(r=>(r.samples?.length||0)>0).length;
    const omron=runs.filter(isComplete).length;
    const samples=runs.reduce(
      (sum,r)=>sum+(r.samples?.length||0),0
    );
    const pct=runs.length?Math.round(100*omron/runs.length):0;

    set('v43FileName',state.fileName||'Belum ada file');
    set('v43LogCount',runs.length);
    set('v43LogFinished',withSamples);
    set('v43LogOmron',omron);
    set('v43LogSamples',samples.toLocaleString('id-ID'));
    set('v43LogCoveragePct',pct+'%');
    set('v43LogCoverageText',
      runs.length
      ? `${omron} dari ${runs.length} run memiliki hasil Omron`
      : 'Belum ada data'
    );

    const bar=el('v43LogCoverageBar');
    if(bar)bar.style.width=pct+'%';
  }

  function acceptLog(name,text){
    const runs=parseLog(text);

    if(!runs.length){
      show('Log tidak memiliki run N V4.3 yang dikenali.',true);
      return;
    }

    state.mode='log';
    state.runs=runs;
    state.selected=runs.at(-1).id;
    state.preset=runs.at(-1).preset;
    state.fileName=name;

    state.session=`log:${name}:${text.length}:${text.slice(0,180)}`;
    state.manualOverrides={};

    render();

    show(`ARSIP LOG · ${runs.length} run dibaca dari ${name}.`);
  }

  function choosePreset(p){
    const match=state.runs.filter(r=>r.preset===p).at(-1);

    if(!match){
      show(`Tidak ada run preset ${p} pada log.`,true);
      return;
    }

    state.selected=match.id;
    state.preset=p;

    render();
    show(`Menampilkan run #${match.id} preset ${p}.`);
  }

  async function importFile(file){
    if(!file)return;

    if(!/\.(txt|log|csv)$/i.test(file.name)){
      show('Format harus .txt, .log, atau .csv.',true);
      return;
    }

    if(file.size>20*1024*1024){
      show('Ukuran log maksimal 20 MB.',true);
      return;
    }

    try {
      acceptLog(file.name,await file.text());
    } catch(error) {
      show('Gagal membaca log: '+error.message,true);
    }
  }

  function initialize(){

    document.addEventListener('click',event=>{
      const preset=event.target.closest?.('#v43App [data-preset]');
      if(!preset)return;

      event.stopImmediatePropagation();
      choosePreset(preset.dataset.preset);
    },true);

    document.querySelectorAll('[data-preset]').forEach(btn=>btn.addEventListener('click',()=>choosePreset(btn.dataset.preset)));
    el('v43LogInput').addEventListener('change',async e=>{
      await importFile(e.target.files?.[0]);
      e.target.value='';
    });

    const drop=el('v43DropZone');

    if(drop){
      ['dragenter','dragover'].forEach(type=>
        drop.addEventListener(type,e=>{
          e.preventDefault();
          drop.classList.add('is-dragging');
        })
      );

      ['dragleave','drop'].forEach(type=>
        drop.addEventListener(type,e=>{
          e.preventDefault();
          drop.classList.remove('is-dragging');
        })
      );

      drop.addEventListener('drop',e=>{
        const files=e.dataTransfer?.files;

        if(files?.length!==1){
          show('Pilih satu file log saja.',true);
          return;
        }

        importFile(files[0]);
      });
    }
    el('v43Export').addEventListener('click',exportCSV);
    el('v43OmronForm').addEventListener('submit',e=>{e.preventDefault();const r=state.runs.find(x=>x.id===state.selected);if(!r)return;const raw=[el('v43OmronSys').value,el('v43OmronDia').value,el('v43OmronBpm').value];const a=raw.map(finite);if(!Number.isInteger(a[0])||!Number.isInteger(a[1])||a[0]<0||a[0]>300||a[1]<0||a[1]>300||a[1]>a[0]||(a[2]!==null&&(!Number.isInteger(a[2])||a[2]<20||a[2]>220))){set('v43SaveMessage','Angka tidak valid: SYS/DIA 0–300, DIA ≤ SYS, BPM opsional 20–220.');return}const saved=storageGet();state.manualOverrides[runKey(r)]={omron_sys:a[0],omron_dia:a[1],omron_bpm:a[2]};saved[runKey(r)]=state.manualOverrides[runKey(r)];if(storageSet(saved)){set('v43SaveMessage',`Hasil run #${r.id} tersimpan lokal. Ekspor CSV agar tidak hilang.`)}else set('v43SaveMessage','Browser tidak mengizinkan penyimpanan; ekspor CSV sebelum keluar.');render()});
    const quick=el('quickApiSettings');if(quick)quick.addEventListener('click',()=>el('v43LogInput')?.click());
    const menu=el('menuToggle');if(menu)menu.addEventListener('click',()=>el('sidebar')?.classList.toggle('open'));
    const navLabels={overview:'Ringkasan',testing:'Filter Preset',monitoring:'Monitoring',results:'Hasil Pengujian',history:'Riwayat'};
    function navigate(){const id=location.hash.replace('#','');set('breadcrumbTitle',navLabels[id]||'Ringkasan');document.querySelectorAll('.side-nav [data-nav]').forEach(a=>a.classList.toggle('active',(id||'overview')===a.dataset.nav));el('sidebar')?.classList.remove('open')}
    window.addEventListener('hashchange',navigate);navigate();
    set('todayLabel',new Date().toLocaleDateString('id-ID',{day:'numeric',month:'short',year:'numeric'}));
    window.addEventListener('resize',()=>{if(state.runs.length)render()});
    render();
    // Offline file import only.
  }
  initialize();
})();
