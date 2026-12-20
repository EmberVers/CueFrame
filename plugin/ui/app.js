'use strict';
(() => {
  const $ = id => document.getElementById(id), all = selector => [...document.querySelectorAll(selector)];
  const native = window.chrome?.webview;
  const embedded = !native && window.parent !== window;
  const post = (action,extra={}) => native?.postMessage({action,...extra});
  const settings = {device:'',mic:true,system:false,gain:10,fps:30,systemVolume:36,enhance:true,quality:1,maxEdge:1920,cursor:true,follow:true};
  let surface='',page='',clip=null,linked='',waiting=false,inserted=false,runningTest=false,player=null;
  let historyBusy=false, historyScroll=0;
  let samples=null, inputs=[], pendingTicket=null, pollTimer=0, retryPayload=null, busy=false;
  const view=CueView,notice=view.setup(post),svg=view.glyph;
  const thumbs=view.thumbnails();
  $('boardBtn').onclick=$('bubbleBoard').onclick=()=>openBoard();
  async function openBoard(name){
    if(waiting||runningTest||clip?.draft||busy)return;
    silence();notice.hide();
    if(embedded){
      busy=true;
      try{
        const reply=await call('cueframe_open',{view:'board'});
        if(reply.state!=='opened')warn('请先完成 CueFrame 窗口里的操作。');
      }catch(e){warn(e.message)}
      finally{busy=false}
      return;
    }
    if(!native)return warn('请从本机 CueFrame 打开参考画板。');
    post('board',{op:'show',name:name||''});
  }
  const size = bytes => bytes>=1073741824?(bytes/1073741824).toFixed(1)+' GB':
    bytes<1048576?Math.ceil(bytes/1024)+' KB':(bytes/1048576).toFixed(1)+' MB';
  let historyLimit=30;
  const meter = peak => Math.min(1, Math.max(0, (20*Math.log10(Math.max(.00001,peak))+60)/60));
  const time = sec => Math.floor(sec/60)+':'+String(Math.floor(sec%60)).padStart(2,'0');
  function toast(text,tone='info'){if(!document.body.classList.contains('mini'))notice.show(text,tone)}
  function warn(text){
    $('notice').textContent=text||'';$('notice').hidden=!text;
    if(text)window.scrollTo(0,0);
  }
  function silence(){
    if(runningTest)clearTest();
    if(player){player.pause();player=null;resetPlayButtons()}
    $('media').querySelector('video')?.pause();
  }
  let hotkeys=[],conflicts=[],keyScope='here',editing=-1,days=7,afterChoice=null,releaseTransport=null;
  const fields={},keyFields=[];
  // Shortcut slots are serialized. Keep the four recording actions at 2–5.
  const recognizeSlot=6;
  const shortcutNames=['截图','录屏','冻结 / 恢复','暂停 / 继续','完成录制','画笔 / 操作','识别视频链接'];
  function changed(key,value){
    if(runningTest)silence();
    settings[key]=typeof value==='number'?Math.round(value):value;
    if(key==='device'||key==='mic')warn('');
    save();
    if(!samples)return;
    if(['mic','device'].includes(key))clearTest();
    else if(['gain','enhance'].includes(key)){silence();post('adjustTest')}
  }
  function mount(key,control){
    const slot=$(key+'Slot');
    if(slot){
      fields[key]?.destroy?.();control.id=key;slot.replaceChildren(control);
    }else view.place(key,control);
    control.dataset.key=key;
    fields[key]=control;
  }
  function option([value,label]){return {value,label}}
  function choices(label,key,options,widget=Gate.SegmentedControl){
    mount(key,widget({label,key,options:options.map(option),value:settings[key],
      searchable:false,onChange:v=>changed(key,v)}));
  }
  function createFields(){
    // The assistant panel keeps its compact audio rows. Desktop settings use
    // the same switches in dedicated rows, with a separate audition action.
    if(native){
      for(const key of ['mic','system']){
        const title=$(key+'Title'),row=$(key+'Row');
        row.querySelector('label').textContent='启用'+title.textContent;
        title.parentElement.after(row);
      }
      $('testSlot').append($('checkMic'));
      $('testRow').after($('testing'));
      $('videoTab').prepend($('picture'));
    }
    for(const key of ['mic','system','enhance','follow','cursor']){
      const label=document.querySelector('label[for="'+key+'"]').textContent;
      mount(key,Gate.Switch({key,label,value:settings[key],onChange:v=>changed(key,v)}));
    }
    choices('录制帧率','fps',[15,30,45,60].map(n=>[n,String(n)]));
    choices('画质','quality',[[0,'节省空间'],[1,'均衡'],[2,'高清']]);
    choices('最长边','maxEdge',[[1280,'1280 px'],[1920,'1920 px'],[2560,'2560 px'],[0,'原始尺寸优先']],Gate.ComboBox);
    // The embedded panel opens settings in the desktop app. Its host may
    // prohibit WebAssembly, so don't initialize unused numeric editors there.
    if(!embedded){
      for(const [key,label,max,unit] of [['gain','麦克风增益',30,' dB'],['systemVolume','系统音量',100,'%']]){
        mount(key,Gate.Slider({label,key,value:settings[key],min:0,max,step:1,unit,onChange:v=>changed(key,v)}));
      }
    }
    mount('days',Gate.ComboBox({label:'自动清理',value:days,searchable:false,
      options:[1,3,7,14,30,90].map(value=>({value,label:value+' 天后'})),onChange:n=>post('days',{days:n})}));
    if(!native)return;
    view.textButton('openLibrary','本地素材','library').onclick=()=>post('openHistory');
    const items=[['audioTab','声音','wave'],['videoTab','录制','inspect'],['keyTab','快捷键','shortcuts'],
      ['storageTab','存储','folder'],['updateTab','更新','download']].map(([id,name,type])=>({id,name,type}));
    // Mount one control at a time so the keyboard and accessibility trees
    // always have a single entry for each category.
    const narrow=matchMedia('(max-width: 499px)');
    function layoutTabs(){
      const old=$('prefTabs').firstElementChild;
      const value=document.querySelector('#prefs .pane:not([hidden])')?.id||'audioTab';
      const props={label:'设置分类',value,onChange:tab};
      const next=narrow.matches
        ?Gate.SegmentedControl({...props,options:items.map(({id,name})=>({value:id,label:name}))})
        :Gate.TreeView({...props,items,showLines:false});
      old?.destroy?.();
      $('prefTabs').replaceChildren(next);
    }
    layoutTabs();narrow.addEventListener('change',layoutTabs);
    view.place('autoUpdate',Gate.Switch({label:'自动检查更新',key:'autoUpdate',value:true,
      onChange:value=>post('automaticUpdates',{value})}));
    shortcutNames.forEach((label,i)=>{
      const row=document.createElement('div');row.className='setting key-row';
      const title=document.createElement('div');title.className='key-title';title.textContent=label;
      const conflict=document.createElement('span');conflict.className='conflict';conflict.hidden=true;conflict.textContent='已占用';
      title.append(conflict);
      const field=document.createElement('div');field.className='key-field';
      const input=Gate.ShortcutInput({label,key:'shortcut'+i,onChange:next=>commitShortcut(i,next)});
      // Observe the public pressed state, including Esc, same-value commits,
      // blur and keyboard activation. The widget owns all key capture.
      const watch=new MutationObserver(records=>{
        for(const {target} of records){
          if(target.getAttribute('aria-pressed')==='true'){
            if(editing!==i){editing=i;post('listenKeys',{value:true})}
          }else if(editing===i){editing=-1;post('listenKeys',{value:false})}
        }
      });
      watch.observe(input,{subtree:true,attributes:true,attributeFilter:['aria-pressed']});
      field.append(input);row.append(title,field);
      $(i<2||i===recognizeSlot?'idleKeys':'activeKeys').append(row);
      keyFields.push({input,conflict});
    });
  }
  function commitShortcut(slot,next){
    const parts=next.split('+'),key=parts.pop();
    const mods=(parts.includes('Alt')?1:0)|(parts.includes('Ctrl')?2:0)|(parts.includes('Shift')?4:0);
    const f=/^F([1-9]|1\d|2[0-4])$/.exec(key);
    const vk=!next?0:f?111+Number(f[1]):/^[A-Z0-9]$/.test(key)?key.charCodeAt(0):-1;
    editing=-1;warn('');
    if(parts.some(p=>!['Ctrl','Shift','Alt'].includes(p))||vk<0||vk===123||(!f&&vk&&!(mods&3))){
      keyFields[slot].input.setValue(hotkeys[slot]?.label||'');
      post('listenKeys',{value:false});
      toast('请用 Ctrl 或 Alt 加字母、数字，或使用功能键（F12 除外）','error');return
    }
    post('updateKey',{slot,vk,mods});
  }
  function drawKeys(){
    $('keyScope').textContent=keyScope==='launcher'?'仅独立窗口响应启动键':
      keyScope==='ambiguous'?'多个会话已打开 · 启动键暂停':'CueFrame 运行时';
    keyFields.forEach(({input,conflict},i)=>{
      if(i!==editing)input.setValue(hotkeys[i]?.label||'');
      conflict.hidden=!conflicts.includes(i);
    });
    if(surface==='bubble'){
      const button=$('bubbleRecognize'),key=hotkeys[recognizeSlot]?.label;
      const state=conflicts.includes(recognizeSlot)?'已占用':keyScope!=='here'?'已暂停':'';
      button.dataset.shortcut=key?[key,state].filter(Boolean).join(' '):'';
      if(key&&!state)button.setAttribute('aria-keyshortcuts',key.replace('Ctrl','Control'));
      else button.removeAttribute('aria-keyshortcuts');
    }
    for(const [i,key] of ['shotKey','videoKey'].entries()){
      const hint=native&&keyScope==='here'&&hotkeys[i]?.label;
      $(key).textContent=conflicts.includes(i)?'已占用':hint||['PNG','MP4'][i];
      $(key).classList.toggle('long-key',$(key).textContent.length>13);
    }
  }
  function endEdit(){
    if(editing>=0){
      const old=editing;editing=-1;keyFields[old].input.cancelEdit();
      post('listenKeys',{value:false});
    }
  }
  function tab(id){
    endEdit();silence();warn('');
    all('.pane').forEach(p=>p.hidden=p.id!==id);
    $('prefTabs').firstElementChild.setValue(id);
    if(id==='keyTab')drawKeys();
    $(id).scrollTop=0;
    window.scrollTo(0,0);
  }
  // Gate dismisses the active hint during capture. Don't also navigate back
  // when that same key reaches the panel.
  const tooltipEscape=new WeakSet();
  document.addEventListener('keydown',e=>{
    if(e.key==='Escape'&&document.querySelector('[role=tooltip]:popover-open'))tooltipEscape.add(e);
  },true);
  document.addEventListener('keydown',e=>{
    if(document.body.classList.contains('in-board')||e.defaultPrevented||e.isComposing||e.key!=='Escape'||document.querySelector('dialog[open]')||
       document.body.classList.contains('mini'))return;
    if(editing>=0){endEdit();return}
    if(document.fullscreenElement||document.querySelector('[popover]:popover-open'))return;
    if(document.body.classList.contains('watching')){post('fullscreen',{value:false});return}
    if(tooltipEscape.has(e)||waiting||!['prefs','history','preview'].includes(page))return;
    $(page==='preview'?'backBtn':'minBtn').click();
  });
  window.addEventListener('blur',endEdit);
  function preferences(id,message=''){
    if(!native)return launch('settings');
    if(surface!=='settings')return post('openSettings',{tab:id||'',message});
    if(page!=='prefs')show('prefs');
    if(id&&$(id)?.matches('#prefs .pane'))tab(id);
    if(message)warn(message);
  }
  function expiry(item){
    if(item.draft)return '未保存';
    if(item.pinned)return '已固定';
    const d=new Date(item.expires*1000);
    return (d.getMonth()+1)+' 月 '+d.getDate()+' 日到期';
  }
  function controls(){
    if(native){
      const toBoard=view.action('toBoardBtn','加入参考画板','layers');
      toBoard.hidden=false;
      toBoard.disabled=waiting||!!clip.draft;
      toBoard.onclick=()=>openBoard(clip?.name);
    }
    $('reveal').hidden=!!clip.draft;
    const keep=view.action('keepBtn','保存 '+days+' 天','save');
    keep.hidden=!clip.draft;
    keep.onclick=()=>saveClip('keep');
    $('discardBtn').hidden=!clip.draft;
    view.pinState($('pinBtn'),clip.pinned,days);
    $('fileLabel').textContent=expiry(clip);
    const copyLabel=clip.video?'复制 MP4':'复制 PNG';
    const copy=view.action('copyBtn',copyLabel,'copy');
    copy.hidden=!linked||inserted;
    copy.onclick=()=>saveClip('copy');
    view.action('retry',clip.video?'重录':'重截','reset').onclick=()=>{
      const video=clip.video;leave(()=>start(video));
    };
    view.textButton('deliver',linked&&!inserted?'加入当前对话':copyLabel,
      linked&&!inserted?'add':'copy','primary',
      linked&&!inserted?'发送后分析素材可能上传文件':(clip.video?'复制视频文件':'复制图片和文件')).disabled=waiting;
    if(waiting)pendingAck();
  }
  function leave(next,cancelled){
    if(waiting||document.querySelector('dialog[open]')){cancelled?.();return}
    if(page!=='preview'||!clip?.draft){next();return}
    silence();afterChoice=next;
    view.ask({id:'decision',title:'保留这份素材？',detail:clip.video?'录屏讲解 · MP4':'截图标注 · PNG',
      actions:[{id:'discard',label:'丢弃'},{id:'cancel',label:'返回',cancel:true},{id:'keep',label:'保存',variant:'primary'}],
      done:action=>saveClip(action),closed:value=>{if(!value){afterChoice=null;cancelled?.()}}});
  }
  function releasePlayer(){
    if(document.body.classList.contains('watching'))post('fullscreen',{value:false});
    releaseTransport?.();releaseTransport=null;
    const media=$('media').querySelector('video,img');
    if(!media)return;
    media.onerror=media.onloadedmetadata=null;media.removeAttribute('src');if(media.tagName==='VIDEO')media.load();
  }
  function saveClip(action,value){
    silence();if(clip.draft)releasePlayer();
    post(action,{name:clip.name,revision:clip.revision,value});
  }
  function nextStep(){
    const next=afterChoice;afterChoice=null;
    if(next)next();
  }
  function show(name){
    if(page==='history'&&name!=='history')thumbs.stop();
    endEdit();
    silence();page=name;warn('');
    all('#studio>section').forEach(s=>s.hidden=s.id!==name);
    $('backBtn').hidden=name!=='preview';
    if(name!=='preview')$('toBoardBtn').hidden=true;
    document.querySelector('#titlebar .logo').toggleAttribute('hidden',!$('backBtn').hidden);
    document.querySelector('h1').textContent=({prefs:'CueFrame 设置',preview:'预览'})[name]||'CueFrame';
    $('settingsBtn').hidden=$('historyBtn').hidden=name!=='home';
    $('session').hidden=!linked||name==='pending';
    $('session').textContent=linked?'#'+linked.slice(0,4).toUpperCase():'';
    if(name!=='preview'){releasePlayer();$('media').replaceChildren()}
    if(name!=='prefs'&&samples)clearTest();
    window.scrollTo(0,0);resize();
  }
  function paint(){
    for(const [key,field] of Object.entries(fields)){
      if(key!=='device')field.setValue(key==='days'?days:settings[key]);
    }
    const missing=native && (!inputs.length || (settings.device&&!inputs.some(s=>s.id===settings.device)));
    $('micInfo').textContent=!settings.mic?'已关闭':missing?'未连接':
      (settings.enhance?'增强 · ':'')+'+'+settings.gain+' dB';
    $('micInfo').classList.toggle('missing',!!missing&&settings.mic);
    $('systemInfo').textContent=settings.system?settings.systemVolume+'%':'已关闭';
    $('permission').hidden=!settings.mic||!missing;
    $('checkMic').disabled=runningTest?false:!settings.mic;
  }
  function renderDevices(list){
    inputs=list;
    if(native&&surface!=='settings')return;
    const options=[{label:'跟随系统默认麦克风',value:''},...list.map(d=>({label:d.name,value:d.id}))];
    if(settings.device&&!list.some(d=>d.id===settings.device))
      options.push({label:'设备已断开，请重新选择',value:settings.device,disabled:true});
    mount('device',Gate.ComboBox({label:'输入设备',key:'device',options,value:settings.device,
      onChange:id=>changed('device',id)}));
    paint();
  }
  function save(){paint();post('save',{settings})}
  function clearTest(){
    runningTest=false;samples=null;post('cancelTest');
    if(player){player.pause();player=null}
    $('comparison').hidden=true;$('testing').hidden=true;
    view.textButton('checkMic','试听','play');$('testTime').textContent='';
    $('checkMic').disabled=!settings.mic;
    $('inputMeter').value=0;$('outputMeter').value=0;
  }
  function renderSample(j){
    runningTest=false;samples=j;
    $('testing').hidden=false;$('comparison').hidden=false;
    view.textButton('checkMic','重录','reset').disabled=false;$('testTime').textContent='';
    $('inputMeter').value=meter(j.max);$('outputMeter').value=meter(j.peak);
    $('diagnosis').textContent=j.heard?j.duration.toFixed(1)+' 秒':'未检测到人声';
    $('applyGain').hidden=!j.heard||j.suggest===settings.gain;view.textButton('applyGain','使用 +'+j.suggest+' dB','','quiet');
    resetPlayButtons();
  }
  function resetPlayButtons(){
    view.textButton('rawPlay','原声','play');
    view.textButton('processedPlay','处理后','play');
  }
  function testMic(){
    if(!native)return launch('settings');
    if(runningTest){$('checkMic').disabled=true;post('finishTest');return}
    if(!inputs.length||(settings.device&&!inputs.some(d=>d.id===settings.device))){
      preferences('audioTab');warn('请连接麦克风并刷新');return;
    }
    silence();warn('');samples=null;runningTest=true;$('testing').hidden=false;$('comparison').hidden=true;
    view.textButton('checkMic','结束','pause','primary');$('testTime').textContent='0.0s';post('test',{settings});
  }
  function start(video,request){
    const active=request?.launchSettings||settings;
    if(waiting||clip?.draft||runningTest)return;
    silence();warn('');if(samples)clearTest();
    if(embedded)return launch(video?'video':'shot');
    if(!native)return warn('请从助手面板或 CueFrame.exe 启动，浏览器预览无法采集桌面。');
    if(video&&active.mic&&(!inputs.length||(active.device&&!inputs.some(d=>d.id===active.device)))){
      preferences('audioTab','未连接麦克风。连接后请刷新设备，或关闭麦克风继续录制。');return;
    }
    post('capture',{video,settings:active,...(request?.link?{launch:request.link}:{})});
  }
  function preview(j){
    releasePlayer();clip=j;show('preview');
    const v=document.createElement(j.video?'video':'img');
    if(j.video){
      v.preload='metadata';v.playsInline=true;
      v.onloadedmetadata=()=>{
        if(v.isConnected&&Number.isFinite(v.duration)&&v.duration>0)
          releaseTransport=view.transport(v,warn,value=>post('fullscreen',{value}));
        else v.controls=true;
      };
    }
    else v.alt='截图预览';
    const d=j.details||{};
    const update=()=>{
      const w=v.videoWidth||v.naturalWidth||d.w,h=v.videoHeight||v.naturalHeight||d.h;
      const duration=d.duration||v.duration;
      $('fileInfo').textContent=[w&&h?w+' × '+h:'',j.video&&duration&&isFinite(duration)?time(duration):'',size(j.bytes),j.video?'MP4':'PNG'].filter(Boolean).join('  ·  ');
    };
    v.addEventListener('loadedmetadata',update);v.addEventListener('durationchange',update);v.addEventListener('load',update);
    v.onerror=()=>warn('当前控件无法预览此素材。文件已保存在本机，可点击文件夹核对。');
    $('media').replaceChildren(v);v.src=j.url;update();
    controls();
    $('reviewNote').classList.toggle('fault',!!d.warning);
    const notes=[];
    if(j.video&&d.targetClosed)notes.push('目标窗口已关闭，录制结束');
    if(j.video&&d.skipped>0)notes.push('跳过 '+d.skipped+' 帧');
    $('reviewNote').textContent=d.warning||notes.join(' · ');
    $('reviewNote').hidden=!$('reviewNote').textContent;
  }
  function pendingAck(){
    view.textButton('deliver','等待面板确认…','','primary').disabled=true;
    for(const id of ['backBtn','historyBtn','settingsBtn','retry','pinBtn'])$(id).disabled=true;
  }
  function historyTitle(item){
    return item.name.replace(/^CueFrame-(\d{4})(\d\d)(\d\d)-(\d\d)(\d\d)(\d\d)-.*/, '$1.$2.$3   $4:$5:$6');
  }
  function editHistory(item,action,value){
    if(historyBusy||page!=='history')return;
    historyBusy=true;warn('');
    if(action==='historyDelete')thumbs.stop();
    const request={name:item.name,revision:item.revision};
    if(action==='historyPin')request.value=value;
    post(action,request);
  }
  function askDelete(item,origin){
    if(historyBusy||document.querySelector('dialog[open]'))return;
    post('confirming',{value:true});
    view.ask({id:'deleteDialog',origin,title:'删除'+(item.pinned?'已固定的':'这份')+(item.video?'录屏':'截图')+'？',
      detail:historyTitle(item)+' · '+(item.video?'MP4':'PNG')+' · '+size(item.bytes),
      actions:[{id:'cancel',label:'取消',cancel:true},{id:'delete',label:'永久删除',icon:'remove'}],
      done:()=>editHistory(item,'historyDelete'),closed:()=>post('confirming',{value:false})});
  }
  function askCleanup(plan){
    if(!plan?.token||historyBusy||page!=='history'||document.querySelector('dialog[open]'))return;
    post('confirming',{value:true});
    view.ask({id:'cleanupDialog',origin:$('clearHistory'),title:'清理未固定素材？',
      detail:'将永久删除 '+plan.count+' 项，共 '+size(plan.bytes)+'。'+(plan.protected?'保留 '+plan.protected+' 项已固定素材。':''),
      actions:[{id:'cancel',label:'取消',cancel:true},{id:'clean',label:'永久删除',icon:'remove'}],
      done:()=>{
        historyBusy=true;warn('');thumbs.stop();
        post('historyClean',{token:plan.token});
      },closed:()=>post('confirming',{value:false})});
  }
  function history(items,changed,cleanup){
    historyBusy=false;
    if(changed&&page!=='history')return;
    const root=$('recent'),active=document.activeElement;
    const focus=active?.matches(':focus-visible')&&root.contains(active);
    const row=active?.closest('.history-entry'),i=[...root.children].indexOf(row);
    const top=changed?window.scrollY:historyScroll;
    if(!changed&&!historyScroll)historyLimit=30;
    if(!changed)show('history');
    thumbs.reset(items);
    $('clearHistory').disabled=!cleanup?.count||!cleanup.token;
    view.contextualTip($('clearHistory'),cleanup?.count?cleanup.count+' 项 · '+size(cleanup.bytes):'没有未固定素材');
    $('clearHistory').onclick=()=>askCleanup(cleanup);
    $('moreHistory').hidden=true;
    $('moreHistory').onclick=null;
    historyScroll=0;clip=null;
    root.querySelectorAll('button').forEach(b=>b.destroy?.());
    root.replaceChildren();
    $('count').textContent=items.length?String(items.length):'';
    if(!items.length){
      const line=document.createElement('div');line.className='empty dot-field';line.innerHTML=svg('folder')+'还没有素材';root.append(line);
      if(focus)$('allFiles').focus({preventScroll:true});
      return;
    }
    function appendRow(item){
      const row=document.createElement('div');row.className='history-entry';row.dataset.name=item.name;
      const open=document.createElement('button');open.className='history-open';
      open.innerHTML='<i class="history-thumb" aria-hidden="true">'+svg(item.video?'cf-record':'image')+'</i>'+
        '<div><span></span><small></small></div>'+svg('next');
      thumbs.watch(open.querySelector('.history-thumb'),item);
      open.querySelector('span').textContent=historyTitle(item);
      open.querySelector('small').textContent=(item.video?'MP4':'PNG')+' · '+size(item.bytes)+' · '+expiry(item);
      open.onclick=()=>{
        if(historyBusy)return;
        historyScroll=window.scrollY;
        post('open',{name:item.name});
      };
      const tools=document.createElement('div');tools.className='history-tools';
      const pin=view.command('固定保存','cf-pin'),remove=view.command('删除','remove');
      pin.classList.add('history-pin');remove.classList.add('history-remove');
      view.pinState(pin,item.pinned,days);
      pin.onclick=()=>editHistory(item,'historyPin',!item.pinned);
      remove.onclick=()=>askDelete(item,remove);
      tools.append(pin);
      if(native){
        const add=view.command('加入参考画板','layers');
        add.classList.add('history-board');
        add.onclick=()=>openBoard(item.name);
        tools.append(add);
      }
      tools.append(remove);
      row.append(open,tools);root.append(row);
    }
    function appendBatch(){
      for(const item of items.slice(root.children.length,historyLimit))appendRow(item);
      $('moreHistory').hidden=root.children.length>=items.length;
    }
    $('moreHistory').onclick=()=>{
      const index=root.children.length;
      historyLimit+=30;appendBatch();
      root.children[index]?.querySelector('.history-open').focus({preventScroll:true});
    };
    appendBatch();
    window.scrollTo(0,top);
    if(focus&&i>=0){
      const next=root.children[Math.min(i,items.length-1)];
      const selector=items[i]?.name===changed&&active.classList.contains('history-pin')?'.history-pin':'.history-open';
      next.querySelector(selector).focus({preventScroll:true});
    }
    resize();
  }
  function updates(j){
    if(surface==='bubble')return view.updateBubble(j);
    if(surface!=='settings')return;
    const fetching=j.phase==='fetching',checking=j.phase==='checking';
    const status=$('updateStatus');
    $('localChannel').hidden=!j.development;
    status.textContent=j.error||(checking?'正在检查…':fetching?(j.local||j.progress===100?'正在校验…':'下载中 '+j.progress+'%'):
      j.available?(j.local?'本地开发版 ':'新版本 ')+j.available:j.phase==='current'?'已是最新版本':'');
    status.classList.toggle('fault',!!j.error);
    $('autoUpdate').setValue(j.automatic);
    const action=view.textButton('updateAction',fetching?'正在更新':checking?'正在检查':
      j.available?'更新并重启':'检查更新',j.available?'download':'reset',j.available?'primary':'normal');
    action.disabled=checking||fetching;
    action.onclick=()=>post(j.available?'installUpdate':'checkUpdate');
  }
  function onNative(j){
    switch(j.event){
      case 'init':{
        const first=!surface;
        surface=j.surface||'bubble';
        document.body.dataset.surface=surface;
        if(j.localFonts)view.useLocalFonts();
        if(surface==='board')return;
        if(surface==='settings'&&first)createFields();
        clip=null;inserted=false;waiting=false;historyScroll=0;afterChoice=null;
        if(samples)clearTest();
        if(j.version)view.versionTip(j.version,j.localFonts);
        $('appVersion').textContent='CueFrame '+(j.version||'');
        if(first&&surface==='settings')updates({phase:'idle',automatic:true});
        linked=j.link||'';days=j.days||7;fields.days?.setValue(days);
        hotkeys=j.keys||[];drawKeys();
        Object.assign(settings,j.settings);renderDevices(j.devices||[]);
        if(surface==='bubble'){
          document.body.classList.add('mini');$('bubble').hidden=false;
          view.measureBubble(post);
          if(j.mode==='video'||j.mode==='shot')start(j.mode==='video',j);
        }else{
          $('studio').hidden=false;
          show(surface==='settings'?'prefs':'history');
        }
        break;
      }
      case 'showTool':
        if(surface==='settings')preferences(j.tab,j.message);
        if(surface==='history'&&!j.resume&&!waiting&&!clip?.draft&&!historyBusy&&
            !document.querySelector('dialog[open]'))post('history');
        break;
      case 'historyCancelled':
        historyBusy=false;
        break;
      case 'hideTool':
        historyBusy=false;
        endEdit();
        notice.hide();
        all('[popover]:popover-open').forEach(p=>p.hidePopover());
        document.querySelector('dialog[open]')?.close('');
        document.activeElement?.blur?.();
        // The native host finishes any in-flight audition on close. Keep its
        // short sample for the next visit instead of cancelling the result.
        if(!runningTest)silence();
        break;
      case 'devices':
        renderDevices(j.devices);
        if(surface==='settings'&&inputs.length&&(!settings.device||inputs.some(d=>d.id===settings.device)))warn('');
        break;
      case 'error':
        if(historyBusy){historyBusy=false;toast(j.error);if(page==='history')post('history',{refresh:true});break}
        silence();afterChoice=null;
        if(page==='preview'&&clip?.draft)preview(clip);
        if(page==='prefs'&&!$('audioTab').hidden)$('permission').hidden=false;
        warn(j.error);break;
      case 'update':updates(j);break;
      case 'days':days=j.value;fields.days?.setValue(days);break;
      case 'preferences':{
        const previousDevice=settings.device;
        Object.assign(settings,j.settings);days=j.days;
        if(surface==='settings'&&previousDevice!==settings.device)renderDevices(inputs);
        else paint();
        if(samples&&!runningTest){silence();post('adjustTest')}
        if(page==='preview'&&clip)controls();
        break;
      }
      case 'historyChanged':
        if(page==='history'&&!historyBusy&&!document.querySelector('dialog[open]'))post('history',{refresh:true});
        break;
      case 'removed':
        if(clip?.name===j.name&&page==='preview'){clip=null;post('history')}
        break;
      case 'bindings':hotkeys=j.keys;conflicts=j.conflicts||[];keyScope=j.scope||'here';drawKeys();break;
      case 'shortcut':if(surface==='bubble'&&keyScope==='here')start(j.video);break;
      case 'recognizing':if(surface==='bubble')view.recognizing(!!j.value);break;
      case 'fullscreen':
        document.body.classList.toggle('watching',j.value);
        $(j.value?'restoreVideo':'maximizeVideo')?.focus({preventScroll:true});
        break;
      case 'selectionPending':{
        if($('pendingSelection')?.open)break;
        let answered=false;
        const choice=discard=>{
          if(answered)return;
          answered=true;post('selectionChoice',{discard});
        };
        view.ask({id:'pendingSelection',title:'上次的选区还在',detail:'放弃后，选区和标注会一起清除。',
          actions:[{id:'discard',label:'放弃选区',icon:'remove'},{id:'resume',label:'继续标注',cancel:true,variant:'primary'}],
          done:action=>choice(action==='discard'),closed:value=>{if(!value)choice(false)}});
        break;
      }
      case 'closing':leave(()=>post('quitDecision',{confirmed:true}),()=>post('quitDecision',{confirmed:false}));break;
      case 'copied':
        if(surface==='bubble')view.flashCopy();
        break;
      case 'discarded':
        clip=null;show('history');
        if(afterChoice)nextStep();
        else post('history');
        break;
      case 'retained':{
        if(j.name!==clip?.name||page!=='preview')return;
        const changed=clip.url!==j.url;
        Object.assign(clip,j);if(changed)preview(clip);else controls();
        nextStep();break;
      }
      case 'detached':
        linked='';waiting=false;
        $('session').hidden=true;
        for(const id of ['backBtn','historyBtn','settingsBtn','retry','pinBtn'])$(id).disabled=false;
        if(page==='preview')controls();
        if(j.quiet)break;
        if(j.timeout)warn('未收到回执，请检查原对话，必要时复制。');
        else toast('已断开对话，仍可本地保存');break;
      case 'toast':toast(j.text);break;
      case 'history':days=j.days||days;history(j.items,j.changed,j.cleanup);break;
      case 'preview':preview(j);break;
      case 'waiting':waiting=true;pendingAck();break;
      case 'ack':
        if(j.name!==clip?.name)return;
        waiting=false;inserted=true;
        for(const id of ['backBtn','historyBtn','settingsBtn','retry','pinBtn'])$(id).disabled=false;
        view.textButton('deliver','已加入草稿','check','primary').disabled=true;
        $('session').hidden=true;break;
      case 'level':
        if(!runningTest)return;
        $('inputMeter').value=meter(j.input);$('outputMeter').value=meter(j.out);
        $('testTime').textContent=j.duration.toFixed(1)+'s';break;
      case 'audition':
        if(runningTest||samples)renderSample(j);break;
    }
  }
  all('[data-act]').forEach(b=>b.onclick=()=>start(b.dataset.act==='video'));
  $('backBtn').onclick=()=>leave(()=>post('history'));
  $('settingsBtn').onclick=$('bubbleSettings').onclick=()=>preferences();
  $('checkMic').onclick=testMic;
  $('dismissTest').onclick=clearTest;
  $('historyBtn').onclick=()=>launch('history');
  $('minBtn').onclick=()=>post('minimize');
  document.querySelector('header').onpointerdown=e=>{
    if(e.button===0&&!e.target.closest('button'))post('drag');
  };
  $('refresh').onclick=()=>post('refresh');
  $('bubble').oncontextmenu=e=>{
    e.preventDefault();
    if(surface==='bubble')post('bubbleMenu');
  };
  $('drag').onpointerdown=e=>{if(e.button===0)post('drag')};
  $('permission').onclick=()=>post('micsettings');
  function listen(isRaw){
    if(!samples)return;
    const same=player&&!player.paused&&player.dataset.mode===String(isRaw);
    silence();resetPlayButtons();if(same)return;
    player=new Audio(isRaw?samples.raw:samples.out);player.dataset.mode=String(isRaw);
    view.textButton(isRaw?'rawPlay':'processedPlay','停止播放','pause');player.onended=resetPlayButtons;
    player.play().catch(()=>warn('没有可用的音频输出，请检查扬声器。'));
  }
  $('rawPlay').onclick=()=>listen(true);$('processedPlay').onclick=()=>listen(false);
  $('applyGain').onclick=()=>{silence();settings.gain=samples.suggest;save();post('adjustTest')};
  $('allFiles').onclick=()=>post('folder');
  $('reveal').onclick=()=>post('reveal',{name:clip.name});
  $('deliver').onclick=()=>saveClip(linked&&!inserted?'deliver':'copy');
  $('discardBtn').onclick=()=>saveClip('discard');
  $('pinBtn').onclick=()=>saveClip('pin',!clip.pinned);

  // The host, not a global "last active thread", owns the target draft.
  let sequence=0, bridgeReady=false, canDraft=false;
  const requests=new Map();
  function notify(method,params){window.parent.postMessage({jsonrpc:'2.0',method,params},'*')}
  function rpc(method,params,timeout=12000){
    const id=++sequence;
    return new Promise((resolve,reject)=>{
      const timer=setTimeout(()=>{requests.delete(id);reject(new Error('面板连接超时，请回原对话确认。'))},timeout);
      requests.set(id,m=>{clearTimeout(timer);m.error?reject(new Error(m.error.message)):resolve(m.result||{})});
      window.parent.postMessage({jsonrpc:'2.0',id,method,params},'*');
    });
  }
  async function call(name,args={}){
    const r=await rpc('tools/call',{name,arguments:args});
    if(r.isError)throw new Error(r.content?.[0]?.text||'CueFrame 暂无响应');
    if(!r.structuredContent)throw new Error('未收到 CueFrame 的返回结果');
    return r.structuredContent;
  }
  function resize(){
    if(embedded&&bridgeReady)requestAnimationFrame(()=>notify('ui/notifications/size-changed',{height:document.querySelector('main').offsetHeight}));
  }
  function resetPending(){
    if(pendingTicket)call('cueframe_detach',{id:pendingTicket}).catch(()=>{});
    clearTimeout(pollTimer);pendingTicket=null;retryPayload=null;busy=false;linked='';
    $('retryDraft').hidden=true;show('home');loadPrefs();
  }
  async function addDraft(){
    if(!pendingTicket||!retryPayload||busy)return;
    const ticket=pendingTicket;
    if(!canDraft){
      call('cueframe_detach',{id:ticket}).catch(()=>{});
      $('pendingTitle').textContent='当前客户端未提供草稿接口';
      $('pendingBody').textContent='请在 CueFrame 窗口复制图片或视频文件，再粘贴到目标对话。';
      return;
    }
    busy=true;$('abandon').disabled=true;$('retryDraft').hidden=true;
    const item=retryPayload;
    try{
      let content=item.image?[{type:'image',mimeType:'image/png',data:item.image}]:[{type:'text',text:item.prompt}];
      const ack=await rpc('ui/message',{role:'user',content,_meta:{'openai/message':{target:'active',send:false}}});
      if(ack.isError)throw new Error('草稿被客户端拒绝');
      if(ticket!==pendingTicket)return;
      retryPayload=null;
      try{await call('cueframe_ack',{id:ticket,name:item.name})}catch{warn('草稿已加入，本机未确认。请勿重复添加。')}
      $('pendingTitle').textContent='已加入当前草稿';
      $('pendingBody').textContent=item.name+'  ·  '+size(item.bytes)+'。请在输入框确认并发送。';
      view.textButton('abandon','再录一段','reset');
    }catch(e){
      $('pendingTitle').textContent='请检查输入框';
      $('pendingBody').textContent='如果草稿里没有这份素材，可以再试一次或在本机窗口复制。';
      $('retryDraft').hidden=false;warn(e.message);
    }finally{busy=false;$('abandon').disabled=false}
  }
  async function poll(ticket){
    if(pendingTicket!==ticket)return;
    try{
      const r=await call('cueframe_collect',{id:ticket});
      if(pendingTicket!==ticket)return;
      if(r.state==='busy'){
        resetPending();warn('请先完成 CueFrame 窗口中的操作。');return
      }
      if(r.state==='closed'||r.state==='expired'){
        const selected=!!retryPayload;resetPending();
        if(selected||r.state==='expired')warn('连接已过期，可从历史重新选择素材。');
        return
      }
      if(r.state==='selected'){
        retryPayload=r;
        if(document.hidden&&canDraft){
          $('pendingTitle').textContent='录制已就绪';$('pendingBody').textContent=r.name;
          $('retryDraft').hidden=false;
        }else await addDraft();
        return;
      }
      if(r.state==='delivered'){resetPending();return}
      pollTimer=setTimeout(()=>poll(ticket),1250);
    }catch(e){
      if(ticket===pendingTicket){warn(e.message);pollTimer=setTimeout(()=>poll(ticket),4500)}
    }
  }
  async function launch(mode){
    if(!embedded){warn('请运行 CueFrame.exe 打开本机窗口。');return}
    if(!bridgeReady||busy||pendingTicket)return;
    busy=true;
    try{
      const result=await call('cueframe_launch',{mode,settings});
      if(!result.id)throw new Error('打开 CueFrame 失败');
      pendingTicket=linked=result.id;
      show('pending');
      $('pendingTitle').textContent='在 CueFrame 窗口继续';
      $('pendingBody').textContent='窗口 #'+linked.slice(0,4).toUpperCase();
      view.textButton('abandon','返回面板','back');
      pollTimer=setTimeout(()=>poll(result.id),1000);
    }catch(e){warn(e.message)}finally{busy=false}
  }
  async function loadPrefs(){
    if(!embedded)return;
    try{const r=await call('cueframe_settings');Object.assign(settings,r.settings);hotkeys=r.keys||[];drawKeys();paint()}catch(e){warn(e.message)}
  }
  $('abandon').onclick=resetPending;$('retryDraft').onclick=()=>{
    if(pendingTicket&&!busy)poll(pendingTicket);
  };
  async function connect(){
    window.addEventListener('message',e=>{
      if(e.source!==window.parent||!e.data||e.data.jsonrpc!=='2.0')return;
      const m=e.data, cb=requests.get(m.id);
      if(cb&&!m.method){requests.delete(m.id);cb(m)}
      if(m.method==='ping')window.parent.postMessage({jsonrpc:'2.0',id:m.id,result:{}},'*');
    });
    try{
      const r=await rpc('ui/initialize',{appInfo:{name:'cueframe',version:'@CUEFRAME_VERSION@'},appCapabilities:{},protocolVersion:'2026-01-26'});
      canDraft=!!r.hostCapabilities?.experimental?.['openai/message'];
      bridgeReady=true;notify('ui/notifications/initialized',{});
      resize();await loadPrefs();
      if(!canDraft)warn('此客户端未声明可编辑草稿接口。可在本机窗口复制后粘贴。');
    }catch(e){warn(e.message+' 也可请求助手「打开 CueFrame 本机窗口」。')}
  }
  if(native){
    document.body.classList.add('native-view');
    native.addEventListener('message',e=>onNative(e.data));
    post('ready');
  }else{
    $('studio').hidden=false;
    createFields();paint();show('home');
    if(embedded){
      new ResizeObserver(resize).observe($('studio'));
      connect();
    }else warn('此页面仅供查看。采集请从 CueFrame 插件或 CueFrame.exe 打开。');
  }
})();

