/* CueFrame • controls.js */
const swatches=['#ff8636','#f4c65e','#54ceaa','#548dec','#b795ed','#ef787e'];
const divider = () => el('i','divider');
const toast = (s,tone='info') => { if (state.active && !state.minimized) ui.toast.show(s,tone); };
function action(label,icon,shortcut,fn,variant='quiet',title='') {
  const button=icon.startsWith('cf-') ? CueView.command(label,icon,variant,title||undefined) :
    Gate.Button({label,icon,iconOnly:true,variant,shortcut:shortcut||'',title:title||''});
  button.onclick=()=>run(()=>fn(button));
  return button;
}
function word(label, icon, fn, variant='normal', shortcut='') {
  const button=Gate.Button({label,icon,variant,shortcut});
  button.onclick=()=>run(()=>fn(button));
  return button;
}
function menuItem(label,icon,shortcut,handler,disabled=false,extra={}) {
  return {label,icon,shortcut,disabled,action:()=>run(handler),...extra};
}
function menu(anchor,entries) {
  const clean=entries.filter(item=>item!==false);
  if (anchor instanceof HTMLElement) anchor.setAttribute('aria-haspopup','menu');
  ui.menu.open(anchor,clean);
}
function dialog(title,content,actions,focus) {
  return new Promise(resolve=>{
    const d=Gate.Dialog({title,content,actions,onClose:answer=>{
      d.destroy(); resolve(answer||'');
    }});
    d.show();
    if (focus) {focus.focus();focus.select?.();}
  });
}
const cancelAction={id:'cancel',label:'取消',cancel:true};
async function textDialog(title, label, value='', multiline=false, placeholder='') {
  const field=Gate.TextInput({label,value,type:multiline?'textarea':'text',placeholder});
  field.classList.add('cf-text-field');
  const input=field.querySelector('input,textarea');
  if (multiline) input.rows=5;
  input.maxLength=multiline?16000:256;
  input.addEventListener('keydown',e=>{
    if (e.key==='Enter' && !e.isComposing && (!multiline||e.ctrlKey)) {
      e.preventDefault();e.stopPropagation();
      field.commitEdit();
      field.closest('dialog')?.close('apply');
    }
  },true);
  const answer=await dialog(title,field,[cancelAction,{id:'apply',label:'确定',variant:'primary'}],input);
  const result=input.value.trim();
  field.destroy?.();
  return answer==='apply'?result:null;
}
async function editText(n) {
  if (!n) return;
  const note=n.type==='note', frame=n.type==='region';
  const editing=frame||note ? [n] : selected().filter(m=>m.type!=='region');
  const title=frame?'注释框名称':note?'编辑便签':'素材标签';
  const value=await textDialog(title,title,frame||note?n.text:n.tag,note,note?'写下观察…':frame?'输入名称':'留空以清除');
  if (value===null) return;
  edit(()=>{for(const item of editing) {if(frame||note)item.text=value||(note?'便签':'注释框');else item.tag=value;}});
}
function pointForNote(point) {
  return point || state.mouse || {x:state.camera.x,y:state.camera.y};
}
async function newNote(point,free=false) {
  const target=!free&&selected().length===1&&current()?.type==='media'?current():null;
  const value=await textDialog('添加便签','便签内容','',true,'写下观察…');
  if (!value) return;
  const p=pointForNote(point), z=state.camera.z;
  const lines=value.split('\n').reduce((sum,s)=>sum+Math.max(1,Math.ceil(s.length/14)),0);
  const n=makeNode({type:'note',x:target?target.x+target.w+16/z:p.x,y:target?target.y:p.y,
    w:224/z,h:clamp(54+lines*22,116,430)/z,text:value,owner:target?.id||'',color:swatches[1]});
  add([n]);ensureVisible(n);
}
async function newRegion(point) {
  const ns=selected(), box=union(ns), p=pointForNote(point), z=state.camera.z;
  const name=await textDialog('新建注释框','注释框名称','',false,'输入名称');
  if (name===null) return;
  const n=makeNode({type:'region',text:name||'注释框',color:swatches[3],
    x:box?box.x-22/z:p.x,y:box?box.y-54/z:p.y,
    w:box?box.w+44/z:420/z,h:box?box.h+76/z:244/z});
  add([n]);ensureVisible(n);
}
async function changeColor() {
  const ns=selected();
  if (!ns.length) return;
  let color=ns[0].color||swatches[0];
  const pick=Gate.ColorPicker({label:'颜色',value:color,alpha:false,swatches,onChange:v=>{color=v;},onPreview:v=>{color=v;}});
  const box=el('div','cf-picker');box.append(pick);
  const answer=await dialog('更改颜色',box,[cancelAction,{id:'set',label:'应用',variant:'primary'}]);
  if (answer && hex(color)) edit(()=>{for(const n of ns)n.color=color;});
  pick.destroy?.();
}
async function changeOpacity() {
  const ns=selected().filter(n=>n.type==='region');
  if (!ns.length) return;
  const saved=ns.map(n=>n.opacity), initial=ns[0].opacity, before=snapshot();
  const change=v=>{ns.forEach(n=>n.opacity=v);viewFrame();};
  const slider=Gate.Slider({label:'填充不透明度',min:0,max:80,step:1,unit:'%',value:initial,onChange:change,onPreview:change});
  const box=el('div','cf-editor');box.append(slider);
  const answer=await dialog('填充不透明度',box,[cancelAction,{id:'apply',label:'应用',variant:'primary'}]);
  if (answer) commit(before);
  else {ns.forEach((n,i)=>n.opacity=saved[i]);viewFrame();}
  slider.destroy?.();
}
function fileMenu(anchor) {
  menu(anchor,[
    menuItem('新建画板','add','Ctrl+K',()=>newBoard()),
    menuItem('打开画板…','open','Ctrl+O',()=>openFile()),
    null,
    menuItem('保存画板','save','Ctrl+S',()=>saveBoard()),
    menuItem('另存为…','external','Ctrl+Shift+S',()=>saveBoard(true)),
    menuItem('关联 .frameref…','link','',associateBoard),
    null,
    menuItem('导入素材…','image','Ctrl+I',()=>importFiles()),
    menuItem('本地素材','library','',historyDrawer),
    menuItem('添加视频链接…','link','',inputUrl)
  ]);
}
function toggleOption(k,v) {
  state.options[k]=v;
  if (k==='top') post('top',{value:v});
  markDirty();viewFrame();
}
function preferences(trigger) {
  if (ui.preferences?.matches(':popover-open')) { ui.preferences.close();return; }
  ui.preferences?.destroy?.();
  const box=el('div','cf-prefs');
  function setting(label,key) {
    const control=Gate.Switch({label,value:state.options[key],onChange:v=>toggleOption(key,v)});
    const row=el('label','cf-pref');row.append(el('span','',label),control);
    box.append(row);
  }
  setting('按原始像素导入','native');
  setting('新视频和 GIF 自动播放','autoplay');
  setting('仅选完全框住的素材','strict');
  const tools=el('div','cf-setup');
  for (const [k,l] of [['video','逐帧与剪辑'],['links','网络视频']]) {
    const b=word(state.tools[k]?'已就绪':'准备组件',state.tools[k]?'confirmed':'download',()=>{
      ui.preferences.close();return prepare(k);
    },'quiet');
    b.disabled=!!state.tools[k];
    const row=el('div','cf-pref');row.append(el('span','',l),b);tools.append(row);
  }
  box.append(tools);
  const pop=ui.preferences=Gate.Popover({title:'画板选项',content:box,align:'end'});
  pop.open(trigger);
}
function arrangeMenu(anchor) {
  menu(anchor,[
    ...[['网格排列','grid','panels'],['横向排列','row','splitV'],['纵向排列','column','splitH']].map(([label,key,icon])=>
      menuItem(label,icon,'',()=>arrange(key))),
    null,
    ...[['左对齐','left','left'],['水平居中','centerX','center'],['右对齐','right','right'],
        ['顶部对齐','top'],['垂直居中','centerY'],['底部对齐','bottom']].map(([l,k,i])=>menuItem(l,i,'',()=>arrange(k))),
    null,menuItem('移至最前','layers','',()=>arrange('front')),menuItem('移至最后','layers','',()=>arrange('back'))
  ]);
}
function selectMenu(anchor) {
  const byType=t=>select(state.nodes.filter(n=>kind(n)===t).map(n=>n.id),null,false);
  const tags=[...new Set(state.nodes.map(n=>n.tag).filter(Boolean))].sort();
  menu(anchor,[
    menuItem('全选','confirmed','Ctrl+A',()=>select(state.nodes.map(n=>n.id))),
    menuItem('反选','reset','Ctrl+Shift+I',invertSelection),
    menuItem('仅选完全框住的素材','contain','',()=>toggleOption('strict',!state.options.strict),false,{current:state.options.strict}),
    null,
    ...[['图片','image'],['视频','video'],['GIF','gif'],['注释框','region'],['便签','note'],['链接','link']].map(([l,t])=>
      menuItem(l,'','',()=>byType(t),!state.nodes.some(n=>kind(n)===t))),
    ...(tags.length?[null,...tags.map(t=>menuItem(t,'tag','',()=>select(state.nodes.filter(n=>n.tag===t).map(n=>n.id),null,false)))]:[])
  ]);
}
function invertSelection() {
  select(state.nodes.filter(n=>!state.ids.has(n.id)).map(n=>n.id),null,false);
}
function contextMenu(anchor,n,point) {
  const ns=selected(), regions=ns.filter(n=>n.type==='region'), ms=movies();
  const it=menuItem;
  const common=[it('选择…','checkbox','',()=>selectMenu(anchor)),it('查看全部','fit','A',()=>fit())];
  if (!n) return menu(anchor,[
    it('导入素材…','image','Ctrl+I',()=>importFiles(point)),it('本地素材','library','',historyDrawer),
    it('粘贴','copy','Ctrl+V',()=>pasteButton(point)),it('添加视频链接…','link','',()=>inputUrl(point)),
    null,it('添加便签','text','Ctrl+N',()=>newNote(point,true)),it('新建注释框','container','C',()=>newRegion(point)),
    null,...common,null,it('操作快捷键','shortcuts','F1',help)
  ]);
  const region=n.type==='region', dynamic=motion(n);
  const media=ns.some(n=>n.type==='media'&&!n.missing);
  const remove=it(region?'移除注释框':'从画板移除','remove','Del',removeSelected,false,{danger:true});
  const entries=[];
  if (region) {
    entries.push(it('选择框内素材','panels','',()=>select(members(regions).map(x=>x.id),null,false)),
      ms.length>0 && it('联播 / 暂停','play','Space',()=>playGroup()),
      it('填充不透明度…','gradient','',changeOpacity));
  } else if (n.type==='link') {
    entries.push(it('重新解析','reset','',()=>probe(n,true)),it('在浏览器打开','external','',()=>post('external',{url:n.url})),
      it('复制网址','copy','Ctrl+C',()=>copyLink(n)));
  } else if(media && n.type==='media' && !n.missing) {
    entries.push(it('复制所选素材','copy','Ctrl+C',()=>copySelected()),
      dynamic&&it('复制当前帧','image','Ctrl+Shift+C',()=>copySelected('frame',n)),
      dynamic&&!!rangeOf(n)&&it('仅复制时间轴选段','range','',()=>copySelected('range',n)),
      it('导出 PNG…','save','',()=>exportMedia(n)),
      dynamic&&!!(n.clip||rangeOf(n))&&it('导出片段…','download','',()=>exportMedia(n,true)));
  }
  if (n.type==='media') entries.push(it('重新定位素材…','locate','',()=>relink(n)));
  if (entries.length) entries.push(null);
  entries.push(it(region?'修改标题…':n.type==='note'?'编辑便签…':'设置标签…','tag','F2',()=>editText(n)),
    it(region?'注释框颜色…':'标签和便签颜色…','swatches','',changeColor));
  if (!region) entries.push(it('添加便签','text','Ctrl+N',()=>newNote(point)),
    it('新建注释框','container','C',()=>newRegion()),null,
    ns.length>1 && it('编组','link','Ctrl+G',()=>group()),
    ns.some(n=>n.owner||n.group) && it('解除编组或跟随','unlink','Ctrl+Shift+G',()=>group(true)),
    it('排列与对齐…','layers','',()=>arrangeMenu(anchor)));
  entries.push(it('选择…','checkbox','',()=>selectMenu(anchor)),it('聚焦所选','fit','F',()=>fit(ns)),null,remove);
  menu(anchor,entries);
}
function help() {
  const list=el('div','cf-guide');
  for (const [title,pairs] of [
    ['文件',[['导入素材 / 粘贴','Ctrl+I / Ctrl+V'],['新建 / 打开','Ctrl+K / Ctrl+O'],['保存 / 另存为','Ctrl+S / Ctrl+Shift+S']]],
    ['画布',[['缩放 / 平移','滚轮 / 中键拖动'],['查看全部 / 聚焦','A / F'],['追加 / 切换 / 减选','Shift / Ctrl / 两者'],['缩放所选','Ctrl + 滚轮'],['注释框 / 便签','C / Ctrl+N'],['标签或改名','F2'],['编组 / 解除','Ctrl+G / Ctrl+Shift+G'],['撤销 / 重做','Ctrl+Z / Ctrl+Shift+Z']]],
    ['看片',[['播放 / 从头联播','空格 / Shift+空格'],['逐帧 / 十帧','← → / Shift+← →'],['画面上逐帧','Alt + 左右拖动'],['首帧 / 末帧','Home / End'],['起点 / 终点 / 清除','[  ] / Alt+X'],['取帧或片段 / 只取帧','K / Shift+S'],['复制素材 / 当前帧','Ctrl+C / Ctrl+Shift+C'],['隐藏工具栏 / 全屏','Tab / F11']]]
  ]) {
    const section=el('section');section.append(el('h3','',title));
    for (const [l,r] of pairs) {const row=el('div');row.append(el('span','',l),el('kbd','',r));section.append(row);}
    list.append(section);
  }
  return dialog('画板快捷键',list,[{label:'关闭',id:'close'}]);
}
function toggleScreen(value = !state.screen) {
  if (value && selected().length===1 && motion(current())) state.solo=current().id;
  else state.solo='';
  state.screen=value;
  root.classList.toggle('is-full',value);
  post('screen',{value}); viewFrame();
}
function zoomOptions() {
  if (ui.zoomPopup?.matches(':popover-open')) {ui.zoomPopup.close();return;}
  ui.zoomPopup?.destroy?.();
  ui.zoomSlider?.destroy?.();
  const previous=state.camera.z;
  let committed=false;
  const apply=n=>zoom(n*naturalScale()/100);
  const slider=ui.zoomSlider=Gate.Slider({label:'画布倍率',value:100*previous/naturalScale(),
    stops:[.3,1,5,12.5,25,50,75,100,125,150,200,300,400,600,800,1600,3200],
    step:.01,dragStep:1,unit:'%',majorTick:100,commitUnchanged:true,
    onPreview:apply,onChange:n=>{committed=true;apply(n);},onCancel:()=>{if(!committed)zoom(previous);}});
  const box=el('div','cf-zoom-options');
  box.append(slider,word('原始像素','reset',()=>{committed=true;ui.zoomPopup.close();apply(100);},'quiet','0'));
  const pop=ui.zoomPopup=Gate.Popover({content:box,side:'top',align:'center',onClose:slider.cancelEdit});
  pop.open(ui.zoom);
}
function setupShell() {
  const style=el('style');style.textContent=boardCSS;document.head.append(style);
  const a=action;
  const head=el('div','cf-head');
  const brand=el('div','cf-brand');brand.innerHTML=glyph('cf-mark');
  const title=el('button','cf-title');
  title.type='button';title.setAttribute('aria-haspopup','menu');
  ui.fileLabel=el('span','','未命名画板');ui.dirty=el('i','cf-dirty');
  title.append(ui.fileLabel,ui.dirty);title.insertAdjacentHTML('beforeend',glyph('down'));
  title.onclick=()=>fileMenu(title);
  ui.save=a('保存画板','save','Ctrl+S',()=>saveBoard());
  ui.undo=a('撤销','undo','Ctrl+Z',()=>stepEdit());
  ui.redo=a('重做','redo','Ctrl+Shift+Z',()=>stepEdit(true));
  const undoGroup=el('div','cf-row cf-undo');undoGroup.append(divider(),ui.undo,ui.redo);
  const handle=el('div','cf-spacer');
  handle.onpointerdown=e=>{ if (!state.screen && e.button===0) native.postMessage({action:'drag'}); };
  ui.importBtn=word('导入','add',()=>importFiles(),'primary','Ctrl+I');
  const history=a('本地素材','library','',historyDrawer);
  ui.takeShot=a('截图到画板','cf-shot','',()=>capture(false));
  ui.takeVideo=a('录屏到画板','cf-record','',()=>capture(true));
  const captureGroup=el('div','cf-row cf-capture');captureGroup.append(ui.importBtn,history,ui.takeShot,ui.takeVideo);
  ui.top=a('窗口置顶','cf-pin','',()=>toggleOption('top',!state.options.top));
  const prefs=a('画板选项','variables','',preferences);
  const guide=a('快捷键','shortcuts','F1',help);guide.classList.add('cf-help');
  const full=a('全屏','fit','F11',()=>toggleScreen());
  const resize=()=>native.postMessage({action:'maximize'});
  ui.maximize=a('最大化画板','shape','',resize);
  ui.restore=a('还原画板','restore','',resize);
  ui.restore.hidden=true;
  const close=a('关闭画板','close','',()=>{flushDraft();post('hide');});
  head.append(brand,title,ui.save,undoGroup,handle,captureGroup,divider(),prefs,guide,ui.top,full,
    divider(),ui.maximize,ui.restore,close);
  ui.outline=el('div','cf-outline'); addHandles(ui.outline,true);
  ui.marquee=el('div','cf-marquee');
  adorn.append(ui.outline,ui.marquee);
  ui.empty=el('div','cf-welcome');
  const art=el('div','cf-welcome-art');
  art.innerHTML='<svg viewBox="0 0 200 105" aria-hidden="true"><g transform="rotate(-13 64 60)"><rect x="22" y="27" width="84" height="61" rx="5"/><path d="M29 78l23-25 14 14 11-10 18 21z"/><circle cx="79" cy="43" r="5"/></g><g transform="rotate(11 132 52)"><rect x="83" y="16" width="91" height="67" rx="6"/><path d="M93 27h71M93 72h71" stroke-dasharray="6 5"/></g><g><rect x="55" y="29" width="94" height="66" rx="6"/><path class="cf-play" d="M95 49v25l20-12.5z"/></g></svg>';
  const buttons=el('div','cf-row');
  buttons.append(word('导入素材','add',()=>importFiles(),'primary','Ctrl+I'),word('打开画板','open',()=>openFile()));
  ui.empty.append(art,el('h2','','参考画板'),el('p','','拖入图片、GIF 或视频，或按 Ctrl+V 粘贴'),buttons);
  ui.status=el('div','cf-count');
  ui.zoom=el('button','cf-zoom');ui.zoom.type='button';
  ui.zoom.setAttribute('aria-haspopup','dialog');
  ui.zoomLabel=el('span');
  ui.zoom.append(ui.zoomLabel);ui.zoom.insertAdjacentHTML('beforeend',glyph('down'));
  Gate.bindTooltip(ui.zoom,'调整画布倍率');
  ui.zoom.onclick=zoomOptions;
  ui.focus=a('聚焦所选','locate','F',()=>fit(selected()));
  ui.arrange=a('排列与对齐','layers','',arrangeMenu);
  ui.copyItems=a('复制所选素材','copy','Ctrl+C',()=>copySelected());
  ui.canvasEdits=el('div','cf-row cf-canvas-edits');
  ui.canvasEdits.append(a('注释框','container','C',()=>newRegion()),
    a('便签','text','Ctrl+N',()=>newNote()),ui.arrange,ui.copyItems);
  ui.groupPlay=a('联播框内素材','play','Space',()=>playGroup());
  ui.groupPause=a('暂停框内素材','pause','Space',()=>playGroup());
  ui.regionActions=el('div','cf-row');
  ui.regionActions.append(ui.groupPlay,ui.groupPause,
    a('选择框内素材','panels','',()=>select(members(selected().filter(n=>n.type==='region')).map(n=>n.id),null,false)),
    a('修改注释框标题','tag','F2',()=>editText(selected().find(n=>n.type==='region'))),
    a('注释框颜色','swatches','',changeColor),
    a('填充不透明度','gradient','',changeOpacity),
    a('移除注释框','remove','Del',removeSelected));
  ui.dock=Gate.ToolBar({label:'画布操作',floating:true,items:[
    a('查看全部','contain','A',()=>fit()),ui.zoom,ui.focus,null,
    ui.canvasEdits,ui.regionActions
  ]});
  ui.dockGroup=ui.canvasEdits.parentElement;
  ui.dock.classList.add('cf-dock');
  ui.busy=el('div','cf-busy');ui.busy.hidden=true;
  ui.toast=Gate.Toast({floating:true});
  ui.menu=Gate.Menu({label:'画板操作'});
  ui.exit=a('退出全屏','restore','Esc',()=>toggleScreen(false));ui.exit.classList.add('cf-full-back');
  backdrop.append(plane,adorn,ui.empty);
  root.append(head,backdrop,ui.status,ui.dock,ui.exit,ui.busy,ui.toast);
  document.body.append(root);
  setupTimeline();
  canvasEvents();
}
