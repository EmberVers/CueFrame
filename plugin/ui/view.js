'use strict';
// The recorder owns the media clock and application state. All standard controls
// come from the public G.A.T.E exports in the local snapshot.
const CueView = (() => {
  const $ = id => document.getElementById(id);
  const glyph = name => name.startsWith('cf-')
    ? '<svg class="symbol" aria-hidden="true"><use href="#'+name+'"/></svg>' : Gate.icon(name);
  function place(id,node){
    const last=$(id);
    if(last){
      last.destroy?.();
      last.replaceWith(node);
    }
    node.id=id;
    return node;
  }
  function command(label,icon,variant='quiet',tip){
    const custom=icon.startsWith('cf-');
    const b=Gate.Button({label,icon:custom?'shape':icon,iconOnly:true,variant,title:tip});
    // Custom glyphs use the public Button's hit area, focus ring and pressed state.
    if(custom){
      const use=document.createElementNS('http://www.w3.org/2000/svg','use');
      use.setAttribute('href','#'+icon);
      b.querySelector('svg').replaceChildren(use);
    }
    return b;
  }
  function action(id,label,icon,variant,tip){return place(id,command(label,icon,variant,tip))}
  function textButton(id,label,icon='',variant='normal',description=''){
    const prev=$(id), same=JSON.stringify([label,icon,variant,description]);
    if(prev?.dataset.state===same)return prev;
    const b=Gate.Button({label,icon,variant,description});
    b.dataset.state=same;
    const focused=prev&&document.activeElement===prev;
    if(prev){
      b.onclick=prev.onclick;b.hidden=prev.hidden;b.disabled=!!prev.disabled;
    }
    place(id,b);
    if(focused)b.focus({preventScroll:true});
    return b;
  }
  // Gate schedules hover and keyboard focus. Only the one-row bubble needs a
  // native surface because WebView popovers cannot extend outside the window.
  function bubbleHints(buttons,post){
    let active=null;
    function hide(){
      if(!active)return;
      active=null;post('bubbleTip');
    }
    for(const button of buttons){
      button.destroy?.();
      button.destroy=Gate.bindTooltip(button,()=>{
        const r=button.getBoundingClientRect();
        if(!r.width||!document.body.classList.contains('mini'))return;
        active=button;
        const label=[button.getAttribute('aria-label'),button.dataset.shortcut].filter(Boolean).join(' · ');
        post('bubbleTip',{label,anchor:(r.x+r.width/2)/innerWidth});
        return null;
      });
      for(const event of ['pointerleave','blur'])button.addEventListener(event,()=>{
        if(active===button)hide();
      });
    }
    for(const event of ['keydown','pointerdown','wheel','scroll','blur','resize'])
      window.addEventListener(event,hide,true);
  }
  let updateBubble;
  function measureBubble(post){
    if(!document.body.classList.contains('mini'))return;
    const bar=$('bubble').querySelector('[role=toolbar]');
    const width=Math.ceil(bar.getBoundingClientRect().width);
    if(width>0&&Math.abs(width-innerWidth)>.5)post('bubbleSize',{width});
  }
  function setup(post){
    for(const h of document.querySelectorAll('[data-icon]'))h.insertAdjacentHTML('afterbegin',glyph(h.dataset.icon));
    action('backBtn','返回','back');
    action('historyBtn','本地历史','timecode');
    action('settingsBtn','设置','variables');
    action('minBtn','关闭窗口','close').classList.add('native');
    const shot=command('截图标注','cf-shot'),video=command('录屏讲解','cf-record');
    shot.dataset.act='shot';video.dataset.act='video';
    const recognize=action('bubbleRecognize','识别视频链接','link');
    recognize.onclick=()=>post('recognize');
    const board=action('bubbleBoard','参考画板','layers');
    const settings=action('bubbleSettings','设置','variables');
    const update=command('更新并重启','download');
    update.id='bubbleUpdate';
    update.onclick=()=>{if(!update.disabled)post('installUpdate')};
    bubbleHints([shot,video,recognize,board,settings,update],post);
    const items=[$('drag'),shot,video,recognize,board,null,settings];
    const toolbar=Gate.ToolBar({label:'CueFrame 气泡',floating:true,items});
    $('bubble').append(toolbar);
    updateBubble=({available,phase,progress,error,local})=>{
      const fetching=phase==='fetching',working=fetching||phase==='checking';
      const label=fetching?(local?'正在校验开发包':'正在更新 '+progress+'%'):phase==='checking'?'正在检查':
        error?'重试更新 · '+error:'更新到'+(local?'本地开发版 ':' ')+available+' 并重启';
      update.setAttribute('aria-label',label);
      update.disabled=working;
      update.style.setProperty('--downloaded',(fetching?progress:0)+'%');
      update.classList.toggle('fetching',fetching);
      if(!!available!==update.isConnected){
        toolbar.setItems(available?[...items,update]:items);
        measureBubble(post);
      }
    };
    action('releaseNotes','查看 GitHub 发布说明','external').onclick=()=>post('releaseNotes');
    textButton('checkMic','试听','play');
    textButton('rawPlay','原声','play');
    textButton('processedPlay','处理后','play');
    textButton('applyGain','使用建议','', 'quiet');
    action('dismissTest','丢弃试听','close');
    action('refresh','刷新输入设备','reset');
    textButton('permission','Windows 麦克风权限','external','quiet');
    action('allFiles','打开目录','folder');
    action('clearHistory','清理未固定','cf-clean').disabled=true;
    textButton('moreHistory','加载更多','','quiet').hidden=true;
    action('reveal','打开文件位置','folder');
    const discard=action('discardBtn','丢弃','remove');
    const retry=action('retry','重新采集','reset');
    const copy=action('copyBtn','复制图片','copy');
    const keep=action('keepBtn','保存','save');
    const pin=action('pinBtn','固定保存','cf-pin');
    $('previewTools').append(Gate.ToolBar({label:'素材操作',items:[keep,pin],trailing:[copy,retry,discard]}));
    textButton('deliver','复制 PNG','copy','primary');
    textButton('retryDraft','加入当前草稿','add','primary');
    textButton('abandon','返回面板','back');
    const toast=Gate.Toast({floating:true});
    toast.id='toast';document.body.append(toast);
    return toast;
  }
  function recognizing(value){
    const button=$('bubbleRecognize');
    button.setAttribute('aria-busy',String(value));
    button.setAttribute('aria-label',value?'取消识别':'识别视频链接');
    button.innerHTML=glyph(value?'close':'link');
  }
  // The check occupies the grip. Copy feedback never reflows the buttons or
  // replaces their handlers while the user is starting another capture.
  let checkTimer;
  function flashCopy(){
    const drag=$('drag');
    clearTimeout(checkTimer);
    drag.innerHTML=glyph('check');
    drag.setAttribute('aria-label','已复制');
    checkTimer=setTimeout(()=>{
      drag.replaceChildren();
      drag.setAttribute('aria-label','拖动 CueFrame');
    },1200);
  }
  function useLocalFonts(){
    if($('fontSheet'))return;
    const css=document.createElement('link');
    css.rel='stylesheet';css.href='fonts/index.css';css.id='fontSheet';
    document.head.append(css);
  }
  function ask({id,title,detail,actions,origin,done,closed}){
    $(id)?.destroy?.();
    const dialog=Gate.Dialog({title,content:detail,actions,onChange:done,onClose:value=>{
      if(!dialog.open)closed?.(value);
    }});
    dialog.id=id;dialog.show(origin);
  }
  // Keep one local decoder alive at most. Only the reduced canvas stays in the
  // list, so a recording is never kept open for the lifetime of a row.
  function thumbnails(){
    const sources=new WeakMap(),queue=new Map(),cache=new Map();
    const key=item=>item.name+':'+item.revision;
    let active=null;
    const observer=new IntersectionObserver(entries=>{
      for(const {target,isIntersecting} of entries){
        const item=sources.get(target);
        if(isIntersecting&&target.isConnected&&item)queue.set(target,item);
        else queue.delete(target);
      }
      if(active&&!queue.has(active.box))active.cancel();
      pump();
    },{rootMargin:'100px 0px'});
    function pump(){
      if(active||!queue.size)return;
      const [box,item]=queue.entries().next().value;
      const media=document.createElement(item.video?'video':'img');
      const timer=setTimeout(()=>finish(),5000);
      active={box,cancel:()=>finish(true)};
      function finish(cancelled=false){
        clearTimeout(timer);
        media.onerror=media.onload=media.onloadeddata=media.onseeked=null;
        media.removeAttribute('src');
        if(item.video)media.load();
        if(!cancelled)observer.unobserve(box);
        queue.delete(box);active=null;
        queueMicrotask(pump);
      }
      function paint(){
        try{
          const w=media.videoWidth||media.naturalWidth,h=media.videoHeight||media.naturalHeight;
          if(!w||!h||!box.isConnected)return;
          const canvas=document.createElement('canvas'),scale=Math.min(160/w,96/h,1);
          canvas.width=Math.max(1,Math.round(w*scale));canvas.height=Math.max(1,Math.round(h*scale));
          const context=canvas.getContext('2d');
          context.imageSmoothingQuality='high';
          context.drawImage(media,0,0,canvas.width,canvas.height);
          box.replaceChildren(canvas);
          cache.set(key(item),canvas);
          if(cache.size>48)cache.delete(cache.keys().next().value);
        }catch{/* A missing or damaged file keeps its media icon. */}
        finally{finish()}
      }
      media.onerror=()=>finish();
      if(item.video){
        media.muted=true;media.preload='auto';media.playsInline=true;
        media.onloadeddata=()=>{
          const at=Math.min(.4,media.duration*.15);
          if(!(at>.04))return paint();
          media.onseeked=paint;
          media.currentTime=at;
        };
      }else{
        media.decoding='async';media.onload=paint;
      }
      media.src=item.url;
    }
    function stop(){
      observer.disconnect();queue.clear();active?.cancel();
    }
    function reset(items){
      stop();
      const keep=new Set(items.map(key));
      for(const id of cache.keys())if(!keep.has(id))cache.delete(id);
    }
    function watch(box,item){
      if(!item.url||!item.revision)return;
      const prior=cache.get(key(item));
      if(prior){box.replaceChildren(prior);return}
      sources.set(box,item);observer.observe(box);
    }
    return {stop,reset,watch};
  }
  function versionTip(version,localFonts){
    const title=document.querySelector('#titlebar h1');
    title.destroy?.();
    title.destroy=Gate.bindTooltip(title,{label:'CueFrame '+version,
      description:localFonts?'MiSans / Gilroy':'',side:'bottom'});
  }
  function contextualTip(button,description){
    button.destroy?.();
    button.destroy=Gate.bindTooltip(button,{label:button.getAttribute('aria-label'),description,side:'bottom'});
  }
  function pinState(button,pinned,days){
    const label=pinned?'取消固定':'固定保存';
    button.setAttribute('aria-label',label);
    button.setAttribute('aria-pressed',String(!!pinned));
    button.querySelector('use').setAttribute('fill',pinned?'currentColor':'none');
    contextualTip(button,pinned?'取消后保留 '+days+' 天':'固定后不会自动清理');
  }
  function clock(sec){
    const n=Math.floor(Number.isFinite(sec)?Math.max(0,sec):0);
    return Math.floor(n/60)+':'+String(n%60).padStart(2,'0');
  }
  function transport(video,failed,fullscreen){
    const host=$('transport'),viewer=$('viewer');
    const events=new AbortController(),{signal}=events;
    const play=command('播放','play'),pause=command('暂停','pause');
    const volume=command('音量','cf-speaker'),muted=command('取消静音','cf-mute');
    const full=command('全屏','fit'),restore=command('退出全屏','cf-restore');
    full.id='maximizeVideo';restore.id='restoreVideo';
    const time=document.createElement('output');
    const volumeControl=Gate.Slider({label:'播放音量',value:100,min:0,max:100,unit:'%',
      onPreview:n=>setVolume(n),onChange:n=>{savedVolume=n;setVolume(n)},onCancel:()=>setVolume(savedVolume)});
    const pop=Gate.Popover({content:volumeControl,title:'播放音量',side:'top',align:'end'});
    let savedVolume=100,drag=null,raf=0;
    function setVolume(n){
      video.muted=false;video.volume=n/100;
      muted.hidden=n>0;volume.hidden=!muted.hidden;
    }
    volume.onclick=()=>pop.open(volume);
    muted.onclick=()=>{savedVolume=100;setVolume(100);volumeControl.setValue(100)};
    const toggle=()=>{
      if(video.paused)video.play().catch(()=>{if(!signal.aborted)failed('无法播放，请检查音频输出。')});
      else video.pause();
    };
    play.onclick=pause.onclick=toggle;
    full.onclick=()=>fullscreen(true);
    restore.onclick=()=>fullscreen(false);
    function seek(n){
      if(drag===null){drag={at:video.currentTime,playing:!video.paused};video.pause()}
      video.currentTime=n/100;
      read();
    }
    function finish(cancel){
      if(!drag)return;
      const {at,playing}=drag;drag=null;
      if(cancel)video.currentTime=at;
      if(playing)video.play().catch(()=>{});
      read();
    }
    // The first fragment in a local MP4 can be shorter than the final duration.
    const duration=()=>Math.max(1,Math.round(video.duration*100));
    let end=duration();
    const makeRail=()=>Gate.Slider({label:'播放位置',min:0,max:end,showValue:false,step:1,value:0,
      onPreview:seek,onChange:n=>{seek(n);finish(false)},onCancel:()=>finish(true)});
    let rail=makeRail();
    video.addEventListener('durationchange',()=>{
      if(!Number.isFinite(video.duration)||duration()===end||video.duration<=0)return;
      end=duration();
      rail.cancelEdit();rail.destroy();
      const next=makeRail();rail.replaceWith(next);rail=next;read();
    },{signal});
    function read(){
      time.textContent=clock(video.currentTime)+' / '+clock(video.duration);
      if(drag===null)rail.setValue(Math.round(video.currentTime*100));
    }
    function tick(){
      read();
      if(!video.paused&&!signal.aborted)raf=requestAnimationFrame(tick);
    }
    function update(){
      const running=!video.paused;
      pause.hidden=!running;play.hidden=running;
      cancelAnimationFrame(raf);tick();
    }
    muted.hidden=true;
    host.hidden=false;host.replaceChildren(play,pause,rail,time,volume,muted,full,restore);
    video.addEventListener('play',update,{signal});
    video.addEventListener('pause',update,{signal});
    video.addEventListener('timeupdate',read,{signal});
    video.addEventListener('click',toggle,{signal});
    viewer.addEventListener('keydown',e=>{
      if(e.target===viewer&&e.code==='Space'){e.preventDefault();toggle()}
    },{signal});
    viewer.tabIndex=0;
    update();
    return ()=>{
      events.abort();cancelAnimationFrame(raf);
      for(const el of [pop,volumeControl,play,pause,rail,volume,muted,full,restore])el.destroy?.();
      host.replaceChildren();host.hidden=true;viewer.removeAttribute('tabindex');
    };
  }
  return {setup,place,action,command,textButton,glyph,pinState,contextualTip,versionTip,ask,transport,useLocalFonts,thumbnails,
    updateBubble:state=>updateBubble(state),measureBubble,flashCopy,recognizing};
})();
