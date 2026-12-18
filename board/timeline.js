// The white playhead and the edit range intentionally use separate tracks.
const timeline = {target:'', drag:null, preview:0, video:null, src:'', frame:0};
function clock(seconds) {
  const ms=Math.max(0,Math.round(seconds*1000)), s=Math.floor(ms/1000);
  const d=n=>String(n).padStart(2,'0');
  return (s>=3600?d(Math.floor(s/3600))+':':'')+d(Math.floor(s%3600/60))+':'+d(s%60)+'.'+String(ms%1000).padStart(3,'0');
}
function percentage(n,f) { return (f-firstOf(n))/Math.max(1,lastOf(n)-firstOf(n))*100+'%'; }
function railFrame(n,clientX,rail) {
  const r=rail.getBoundingClientRect();
  return firstOf(n)+Math.round(clamp((clientX-r.left)/r.width,0,1)*(lastOf(n)-firstOf(n)));
}
function previewOff(clear=false) {
  ui.peek.hidden=true;
  ++timeline.preview;
  if (clear) {
    dropVideo(timeline.video);timeline.video=null; timeline.src='';
    ui.peekMedia.replaceChildren();
  }
}
async function peek(n,e) {
  if (!infoOf(n) || timeline.drag) return;
  const p=players.get(n.id), f=railFrame(n,e.clientX,e.currentTarget);
  const t=atTime(infoOf(n),f)-atTime(infoOf(n),firstOf(n)), id=++timeline.preview;
  ui.peekText.textContent='第 '+(f-firstOf(n)+1)+' 帧   ·   '+clock(t);
  ui.peek.hidden=false;
  const r=ui.timeline.getBoundingClientRect(), w=ui.peek.offsetWidth;
  ui.peek.style.left=clamp(e.clientX-r.left-w/2,0,Math.max(0,r.width-w))+'px';
  if (p?.canvas && p.decoder) {
    try {
      const {image}=await p.decoder.decode({frameIndex:f-1});
      try {
        if (id===timeline.preview) {
          const c=el('canvas');c.width=196; c.height=clamp(Math.round(c.width*image.displayHeight/image.displayWidth),1,224);
          c.getContext('2d').drawImage(image,0,0,c.width,c.height);
          ui.peekMedia.replaceChildren(c);
        }
      } finally { image.close(); }
    } catch {}
  } else if(p?.source) {
    if (p.source!==timeline.src || !timeline.video) {
      dropVideo(timeline.video);
      timeline.src=p.source;
      timeline.video=loadVideo(p.source);
      ui.peekMedia.replaceChildren(timeline.video);
    }
    const v=timeline.video;
    if (n.clip) {
      v.style.visibility='hidden';
      v.onseeked=()=>{
        if (id===timeline.preview && !v.seeking && frameAt(infoOf(n),v.currentTime)===f)
          v.style.visibility='';
      };
    }
    v.currentTime=frameTime(n,f);
  }
}
function syncTime() {
  const n=primaryMovie();
  if (!n || !ui.timeline || ui.timeline.hidden || timeline.target!==n.id) return;
  const ns=movies(), playing=ns.some(x=>players.get(x.id)?.play), info=infoOf(n), p=players.get(n.id);
  ui.play.hidden=playing; ui.pause.hidden=!playing;
  ui.loop.setAttribute('aria-pressed',String(n.loop));
  ui.together.hidden=ns.length<=1;
  ui.together.textContent=ns.length+' 项联播';
  if (ui.speedValue!==n.speed) {
    ui.speedValue=n.speed; ui.speed.setValue(n.speed);
  }
  const marked=!!(n.in||n.out), span=rangeOf(n);
  ui.rail.hidden=!info;
  ui.noTime.hidden=!!info;
  ui.frameBox.hidden=!info;
  ui.track.hidden=!marked;
  ui.time.hidden=!info;
  ui.clipTools.hidden=!info;
  ui.stepBefore.disabled=ui.stepAfter.disabled=!info;
  if (!info) {
    ui.noTime.textContent=p?.error||p?.indexError||(p?.busy?'正在建立帧索引…':'准备逐帧工具');
    ui.noTime.disabled=!!p?.busy; return;
  }
  const count=lastOf(n)-firstOf(n)+1, f=clamp(n.frame-firstOf(n)+1,1,count);
  if (document.activeElement!==ui.frameInput && ui.frameInput.value!==String(f)) ui.frameField.setValue(String(f));
  ui.frameTotal.textContent='/ '+count;
  ui.time.textContent=clock(atTime(info,n.frame)-atTime(info,firstOf(n)));
  ui.rail.style.setProperty('--head',percentage(n,n.frame));
  ui.rail.setAttribute('aria-valuemax',String(count));
  ui.rail.setAttribute('aria-valuenow',String(f));
  ui.markIn.setAttribute('aria-pressed',String(!!n.in));
  ui.markOut.setAttribute('aria-pressed',String(!!n.out));
  ui.captureFrame.hidden=!!span;ui.captureRange.hidden=!span;
  ui.clear.hidden=!marked;
  if (marked) {
    const a=n.in||firstOf(n), b=n.out||lastOf(n);
    ui.rail.style.setProperty('--a',percentage(n,a));
    ui.rail.style.setProperty('--b',percentage(n,b));
    ui.track.style.setProperty('--a',percentage(n,a));
    ui.track.style.setProperty('--b',percentage(n,b));
    ui.track.classList.toggle('single',!span);
    ui.track.classList.toggle('no-start',!n.in);
    ui.track.classList.toggle('no-end',!n.out);
    ui.rangeText.textContent=span? (a-firstOf(n)+1)+' – '+(b-firstOf(n)+1)+'   ·   '+(b-a+1)+' 帧':(n.in?'起点 ':'终点 ')+((n.in||n.out)-firstOf(n)+1);
  } else {
    ui.rail.style.removeProperty('--a'); ui.rail.style.removeProperty('--b');
  }
}
function updateTimeline() {
  const n=primaryMovie();
  const visible=!!n&&!state.clean;
  ui.timeline.hidden=!visible;
  ui.dock.hidden=visible || !!state.solo || state.clean;
  const host=visible ? ui.movieEdits : ui.dockGroup;
  if (ui.canvasEdits.parentElement!==host) host.insertBefore(ui.canvasEdits,visible?null:ui.regionActions);
  root.classList.toggle('with-timeline',visible);
  if (timeline.target !== n?.id) {
    previewOff(true);
    timeline.target=n?.id;
  }
  if (visible) syncTime();
}
function railInteraction(rail,isRange) {
  function move(e) {
    const d=timeline.drag,n=primaryMovie();
    if (!d) { if (n) run(()=>peek(n,e));return; }
    if (d.pointer!==e.pointerId || !n || d.node!==n) return;
    const f=railFrame(n,e.clientX,rail);
    if (!isRange) return seek(n,f);
    let playhead=f;
    if (d.kind==='span') {
      const delta=clamp(f-d.grab,firstOf(n)-d.start,lastOf(n)-d.end);
      n.in=d.start+delta; n.out=d.end+delta;
      playhead=d.grab+delta;
    } else {
      n.in=d.a;n.out=d.b;setMark(n,d.kind,f);
    }
    seek(n,playhead);
  }
  function end(e,cancel=false) {
    const d=timeline.drag;
    if (!d || e.pointerId!==d.pointer) return;
    if (!cancel) move(e);
    timeline.drag=null;
    if (rail.hasPointerCapture(d.pointer)) rail.releasePointerCapture(d.pointer);
    if (isRange && (d.a!==d.node.in || d.b!==d.node.out)) {
      if (cancel) { d.node.in=d.a; d.node.out=d.b; syncTime(); }
      else commit(d.snapshot);
    }
    deferDraft();
  }
  rail.onpointerdown=e=>{
    const n=primaryMovie();
    if (e.button!==0 || !n || !infoOf(n) || timeline.drag) return;
    e.preventDefault(); e.stopPropagation(); previewOff();
    const f=railFrame(n,e.clientX,rail), a=n.in||firstOf(n), b=n.out||lastOf(n);
    let which=e.target.dataset.handle;
    if (!which || (which==='span' && !rangeOf(n))) which=Math.abs(a-f)<=Math.abs(b-f)?'in':'out';
    timeline.drag={pointer:e.pointerId,node:n,a:n.in,b:n.out,start:a,end:b,grab:f,kind:which,
      snapshot:isRange?snapshot():null};
    rail.setPointerCapture(e.pointerId);
    move(e);
  };
  rail.onpointermove=move;
  rail.onpointerup=e=>end(e);
  rail.onpointercancel=e=>end(e,true);
  rail.onlostpointercapture=e=>end(e,true);
  rail.onpointerleave=()=>previewOff();
  rail.oncontextmenu=e=>{e.preventDefault();previewOff();mark('clear');};
}
function setupTimeline() {
  const a=action;
  const tray=ui.timeline=el('div','cf-time-box');
  tray.hidden=true;
  const rail=ui.rail=el('div','cf-time-rail');
  rail.tabIndex=0;rail.setAttribute('role','slider');rail.setAttribute('aria-label','播放位置');rail.setAttribute('aria-valuemin','1');
  rail.append(el('i','cf-base'),el('i','cf-tick-range'),el('i','cf-elapsed'),el('i','cf-playhead'));
  const track=ui.track=el('div','cf-time-range');
  const leading=el('i','cf-in'), trailing=el('i','cf-out'), span=el('i','cf-range-span');
  leading.dataset.handle='in';trailing.dataset.handle='out';span.dataset.handle='span';
  ui.rangeText=el('span','cf-range-caption');
  track.append(span,leading,trailing,ui.rangeText);
  track.hidden=true;
  railInteraction(track,true);railInteraction(rail,false);
  ui.stepBefore=a('上一帧','frameBack','←',()=>stepFrame(-1));
  ui.stepAfter=a('下一帧','frameNext','→',()=>stepFrame(1));
  ui.play=a('播放','play','Space',()=>playGroup());
  ui.pause=a('暂停','pause','Space',()=>playGroup());
  ui.pause.hidden=true;
  ui.loop=a('循环','loop','',()=>setMovieOption('loop',!primaryMovie()?.loop));
  const fps=[.1,.25,.5,.75,1,1.25,1.5,2,3,4];
  ui.speed=Gate.ComboBox({label:'播放倍速',value:1,options:fps.map(value=>({value,label:value+'×'})),
    searchable:false,onChange:v=>setMovieOption('speed',v)});
  const rate=el('div','cf-rate');rate.append(ui.speed);
  ui.frameBox=el('div','cf-frame-box');
  ui.frameField=Gate.TextInput({label:'帧号',value:'1'});
  ui.frameField.classList.add('cf-frame-field');
  ui.frameInput=ui.frameField.querySelector('input');
  ui.frameInput.inputMode='numeric';
  ui.frameInput.addEventListener('keydown',e=>{
    if (e.isComposing) return;
    const n=primaryMovie();
    if (!n) return;
    if (e.key==='Enter') {
      e.stopPropagation();e.preventDefault();
      const f=Number(ui.frameInput.value);
      if (Number.isInteger(f)) seek(n,firstOf(n)+f-1);
      backdrop.focus();syncTime();
    } else if (e.key==='Escape') {e.stopPropagation();backdrop.focus();syncTime();}
  },true);
  ui.frameInput.addEventListener('blur',()=>queueMicrotask(syncTime));
  ui.frameTotal=el('span');
  ui.frameBox.append(ui.frameField,ui.frameTotal);
  ui.time=el('span','cf-time');
  ui.together=el('span','cf-together');
  ui.markIn=word('起点','',()=>mark('in'),'quiet','[');
  ui.markOut=word('终点','',()=>mark('out'),'quiet',']');
  ui.clear=a('清除选段','close','Alt+X',()=>mark('clear'));
  ui.captureFrame=word('取帧','image',()=>extract(),'primary','K');
  ui.captureRange=word('取段','range',()=>extract(),'primary','K');
  ui.clipTools=el('div','cf-row cf-clip-tools');
  ui.clipTools.append(ui.markIn,ui.markOut,ui.clear,ui.captureFrame,ui.captureRange);
  ui.noTime=word('准备逐帧工具','',()=>prepare('video'),'quiet');
  ui.noTime.classList.add('cf-no-time');
  const items=el('div','cf-time-row');
  ui.movieEdits=el('div','cf-movie-edits');
  items.append(ui.stepBefore,ui.play,ui.pause,ui.stepAfter,ui.frameBox,ui.time,ui.noTime,
    ui.together,el('div','cf-spacer'),ui.movieEdits,rate,ui.loop,divider(),ui.clipTools);
  ui.peek=el('div','cf-peek');
  ui.peek.hidden=true;
  ui.peekMedia=el('div','cf-peek-media');ui.peekText=el('span');
  ui.peek.append(ui.peekMedia,ui.peekText);
  tray.append(ui.peek,track,rail,items);
  root.append(tray);
  new ResizeObserver(()=>{
    if (!tray.hidden) root.style.setProperty('--time-height',tray.offsetHeight+'px');
  }).observe(tray);
}
