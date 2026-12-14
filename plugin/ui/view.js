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
    if(!icon.startsWith('cf-'))return Gate.Button({label,icon,iconOnly:true,variant,title:tip});
    // Capture and thumbtack glyphs are specific to CueFrame.
    const b=document.createElement('button');
    b.className='gate-tool cue-tool';
    b.type='button';b.innerHTML=glyph(icon);b.setAttribute('aria-label',label);
    b.destroy=Gate.bindTooltip(b,()=>({label:b.getAttribute('aria-label'),description:b.dataset.detail}));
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
  function setup(){
    for(const h of document.querySelectorAll('[data-icon]'))h.insertAdjacentHTML('afterbegin',glyph(h.dataset.icon));
    action('backBtn','返回','back');
    action('historyBtn','本地历史','timecode');
    action('settingsBtn','设置','variables');
    for(const [id,label,name] of [['compactBtn','桌面气泡','toolbar'],['minBtn','收起到托盘','minus'],['exitBtn','关闭','close']])
      action(id,label,name).classList.add('native');
    const shot=command('截图标注','cf-shot'),video=command('录屏讲解','cf-record');
    shot.dataset.act='shot';video.dataset.act='video';
    const expand=action('expandBtn','展开','external');
    // This window is only one row high. The host can show native titles
    // outside its bounds, leaving the three commands unobstructed.
    for(const button of [video,shot,expand]){
      button.destroy?.();
      button.title=button.getAttribute('aria-label');
    }
    $('bubble').append(Gate.ToolBar({label:'CueFrame 气泡',floating:true,items:[$('drag'),video,shot,null,expand]}));
    textButton('checkMic','试听','play');
    textButton('rawPlay','原声','play');
    textButton('processedPlay','处理后','play');
    textButton('applyGain','使用建议','', 'quiet');
    action('dismissTest','丢弃试听','close');
    action('refresh','刷新输入设备','reset');
    textButton('permission','Windows 麦克风权限','external','quiet');
    action('allFiles','打开目录','folder');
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
  function pinState(button,pinned,days){
    button.setAttribute('aria-label',pinned?'取消固定':'固定保存');
    button.setAttribute('aria-pressed',String(!!pinned));
    button.dataset.detail=pinned?days+' 天后自动清理':'';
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
  return {setup,place,action,command,textButton,glyph,pinState,ask,transport,useLocalFonts};
})();
