function formatBytes(value) {
  if (!Number.isFinite(value) || value<=0) return '';
  const units=['B','KB','MB','GB'], i=clamp(Math.floor(Math.log(value)/Math.log(1024)),0,3);
  return (value/1024**i).toFixed(i?1:0)+' '+units[i];
}
async function work(label,op,args={},opts={}) {
  let shown=false, message=label;
  const request=ask(op,args,{...opts,progress:value=>{
    if (Number.isFinite(value.percent)) message=label+'  '+value.percent+'%';
    else if (value.total>1) message=label+'  '+value.done+' / '+value.total;
    if (shown) ui.busyText.textContent=message;
  }});
  state.pending++;
  const timer=setTimeout(()=>{
    if (!ui.busy.hidden) return;
    shown=true;
    ui.busyText.textContent=message; ui.busy.hidden=false;
    ui.cancelJob.onclick=()=>{post('cancel',{task:request.id});ui.busyText.textContent='正在取消…';};
  },380);
  try { return await request; }
  finally {
    clearTimeout(timer);state.pending--;
    if (shown) {ui.busy.hidden=true;ui.cancelJob.onclick=null;}
  }
}
async function associateBoard() {
  const accept=await dialog('关联 .frameref 文件',
    '将当前 CueFrame 添加到 Windows 的“打开方式”。保留已有的默认应用，不修改 .pur 文件的打开方式。',
    [cancelAction,{id:'add',label:'添加',variant:'primary'}]);
  if (!accept) return;
  await ask('associate');
  toast('已添加到 .frameref 的打开方式','success');
}
async function prepare(key) {
  if (state.tools[key]) return true;
  const video=key==='video';
  const answer=await dialog(video?'准备逐帧与剪辑组件':'准备网络视频组件',
    video?'从发布源下载并校验 FFmpeg 与 FFprobe（约 114 MB）。只供本机 CueFrame 使用，截图和录屏不依赖此下载。':
    '从发布源下载并校验 yt-dlp（约 23 MB）。只处理公开链接，不读取浏览器登录信息。',
    [cancelAction,{label:'下载并准备',id:'prepare',icon:'download',variant:'primary'}]);
  if (!answer) return false;
  state.tools=await work('正在准备组件','prepare',{kind:key});
  if (video) { indexes.clear();refreshPlayers(); }
  toast('组件已就绪','success');
  return true;
}
async function addAssets(result,point,options={}) {
  if (!result || result.cancelled) return;
  if (result.open) return openFile(true);
  const generation=state.generation;
  const nodes=(result.assets||[]).map(asset=>makeNode({...asset,type:'media'}));
  if (!nodes.length) return;
  const opts=state.options;
  state.pending++;
  try { await measureNodes(nodes); } finally { state.pending--; }
  if (generation!==state.generation) return;
  const z=state.camera.z, v=viewport();
  for (const n of nodes) {
    if (!opts.native) {
      const factor=Math.min(1,(options.maxW||480)/(n.w*z),320/(n.h*z));
      n.w*=factor;n.h*=factor;
    }
  }
  const first=!state.nodes.length;
  layoutGrid(nodes,{x:0,y:0},undefined,24/z);
  const box=union(nodes);
  let loc=point;
  if (!loc) {
    if (first) loc={x:state.camera.x-box.w/2,y:state.camera.y-box.h/2};
    else {
      const placed=union(state.nodes.filter(n=>n.type!=='region'))||union(state.nodes);
      loc={x:placed.x+placed.w+28/z,y:placed.y};
    }
  }
  for (const n of nodes) { n.x+=loc.x; n.y+=loc.y; }
  add(nodes,nodes.at(-1).id);
  for (const n of nodes) {
    const p=players.get(n.id);
    if (p) p.play=opts.autoplay;
  }
  if (first || (!point && state.nodes.length>nodes.length)) fit(state.nodes,false);
  else if (nodes.length>1 || box.w*z>v.width || box.h*z>v.height) fit(nodes,false);
  if (result.rejected?.length) toast('已跳过 '+result.rejected.length+' 个不可读取的文件');
  if (!state.tools.video && nodes.some(motion)) toast('可在画板选项中准备逐帧与剪辑组件');
  viewFrame();
}
async function importFiles(point) {
  return addAssets(await work('正在导入','import'),point);
}
async function relink(node) {
  const res=await work('重新定位','relink');
  if (res.cancelled || !get(node.id)) return;
  const source=res.assets?.[0];
  if (!source) return;
  const next={...node,key:source.key,name:source.name,missing:false};
  if (kind(next)!==kind(node)) Object.assign(next,{a:1,b:0,clip:false,frame:1,in:0,out:0});
  layers.get(node.id)?.remove(); layers.delete(node.id); releasePlayer(node.id);
  edit(()=>Object.assign(node,next));
}
async function restoreBoard(result) {
  state.loading=true; state.generation++; clearTimeout(draftTimer);
  const saved=result.doc;
  const nodes=saved.nodes.map(makeNode);
  try {
    await measureNodes(nodes);
    for(const id of [...players.keys()]) releasePlayer(id);
    for(const id of [...linkTasks.keys()]) cancelLink(id);
    for(const layer of layers.values()) layer.remove();
    layers.clear(); linkTasks.clear();
    clearGifCache();
    const keys=new Set(nodes.map(n=>n.key).filter(Boolean));
    for (const k of metadata.keys()) if (!keys.has(k)) metadata.delete(k);
    for (const k of proxies.keys()) if (!keys.has(k)) proxies.delete(k);
    state.nodes=nodes;
    state.options=freshOptions();
    for (const key of Object.keys(state.options))
      if (typeof saved.options?.[key]==='boolean') state.options[key]=saved.options[key];
    post('top',{value:state.options.top});
    state.name=text(result.title);
    state.saved=!!result.saved; state.dirty=!!result.dirty;
    state.undo=[];state.redo=[];state.primary='';state.ids.clear();state.solo='';state.clean=false;
    state.tools=result.tools||state.tools; state.rev=0;
    state.initialized=true;
    reconcile();
    if (saved.camera?.z>0 && Number.isFinite(saved.camera.z)) {
      state.camera={x:number(saved.camera.x), y:number(saved.camera.y), z:clamp(saved.camera.z,.003,32)};
    } else fit(nodes,false);
    if (saved.skipped) toast('已跳过 '+saved.skipped+' 项未内嵌或暂不支持的内容');
    else if (nodes.some(n=>n.missing)) toast('部分素材丢失，可右键重新定位');
  } finally { state.loading=false; viewFrame(); }
  flushDraft();
}
async function confirmReplace() {
  if (state.saving || state.pending || state.loading) { toast('请先完成或取消当前操作');return false; }
  if (!state.dirty) return true;
  const choice=await dialog('保存当前画板？','继续操作会替换这份未保存的画板。',[
    {id:'skip',label:'不保存'},cancelAction,{id:'save',label:'保存',variant:'primary'}]);
  if (choice==='save') return !!(await saveBoard());
  return choice==='skip';
}
async function newBoard() {
  if (!await confirmReplace()) return;
  await ask('reset');
  await restoreBoard({doc:{nodes:[]}});
}
async function openFile(pending=false) {
  if (!await confirmReplace()) { if (pending) post('release');return; }
  clearTimeout(draftTimer); state.loading=true;
  try {
    const result=await work('正在打开画板','open',{pending});
    if (!result.cancelled) await restoreBoard(result);
  } finally {state.loading=false; viewFrame();}
}
async function saveBoard(as=false) {
  if (state.saving || state.loading || !state.initialized || state.gesture) return false;
  const clips=state.nodes.some(n=>n.clip);
  const links=state.nodes.some(n=>n.type==='link');
  if ((clips || links) && (as || !state.saved)) {
    const warnings=[clips?'片段会连同完整原视频及原声一起打包。':'',links?'链接会保存完整网址，可能包含分享参数。':''].join('');
    if (!await dialog('保存可分享画板',warnings,[cancelAction,{id:'save',label:'继续保存',variant:'primary'}])) return false;
  }
  state.saving=true;viewFrame();
  const rev=state.rev;
  try {
    const result=await work('正在打包','save',{doc:photo(),as});
    if (result.cancelled) return false;
    state.saved=true; state.dirty=state.rev!==rev;
    state.name=result.title;
    flushDraft();
    toast('已保存 '+state.name+'.frameref','success');
    return !state.dirty;
  } finally {state.saving=false;viewFrame();}
}
async function exitBoard() {
  if (state.pending || state.loading || state.saving) {toast('请先完成或取消当前操作');return;}
  let action='keep';
  if (state.dirty) action=await dialog('退出 CueFrame？','可以保留本机草稿，下次打开画板时继续。',[
    cancelAction,{id:'keep',label:'保留草稿并退出'},{id:'save',label:'保存并退出',variant:'primary'}]);
  if (!action || (action==='save'&&!await saveBoard())) return;
  post('exit',{doc:photo()});
}
function capture(video) {
  if (state.loading || state.gesture || state.saving) return;
  flushDraft();
  post('capture',{video});
}
async function requireFrame(n) {
  if (!motion(n)) return false;
  if (!state.tools.video && !await prepare('video')) return false;
  await getIndex(n.key);
  if (!get(n.id)) return false;
  normalizeFrames(n);
  return true;
}
async function extract(force=false) {
  const n=primaryMovie();
  if (!n) return;
  const frame=n.frame, marked=!force && rangeOf(n);
  if (!await requireFrame(n)) return;
  if (state.solo) toggleScreen(false);
  let next;
  if (marked) {
    next=makeNode({...n,id:uid(),...nextPlace(n),a:marked[0],b:marked[1],clip:true,frame:marked[0],
      in:0,out:0,group:'',owner:''});
  } else {
    const output=await work('正在提取原帧','render',{items:[{mode:'frame',key:n.key,first:frame}]});
    if (!get(n.id)) return;
    next=makeNode({type:'media',name:n.name.replace(/\.[^.]+$/,'')+' · '+frame+'.png',
      ...nextPlace(n),key:output.asset.key,angle:n.angle,flipX:n.flipX,flipY:n.flipY});
  }
  add([next]);
  // K can build a row of stills without having to reselect the movie.
  if (!marked) {
    select([n.id],n.id,false);
    const r=boxOf(next);
    if (r.x+r.w>viewport().width-16) fit([n,next],false);
    else ensureVisible(next);
  } else ensureVisible(next);
}
function itemRequest(n,mode='auto') {
  if (mode==='frame') return {key:n.key,mode:'frame',first:n.frame};
  const r=mode==='range'?rangeOf(n):null;
  if (mode==='range' && (!r || !motion(n))) throw Error('请先设置有效的选段');
  if ((r || n.clip) && motion(n))
    return {key:n.key,mode:'clip',first:r?.[0]||n.a,last:r?.[1]||n.b};
  return {key:n.key,mode:'original'};
}
async function copySelected(mode='auto',target) {
  if (state.pending && !state.initialized) return;
  if (mode==='auto' && current()?.type==='link' && state.ids.size===1) return copyLink(current());
  if (target && get(target.id)!==target) return;
  const choice=target || (current()?.type==='media'?current():primaryMovie());
  const ns=(mode==='auto'?selected():[choice]).filter(n=>n?.type==='media'&&!n.missing);
  if (!ns.length) return;
  const items=ns.map(n=>itemRequest(n,mode));
  for (const [i,item] of items.entries())
    if (item.mode!=='original' && motion(ns[i]) && !await requireFrame(ns[i])) return;
  const result=await work('正在准备剪贴板','copy',{items});
  if (!result.cancelled) toast(items.length>1?'已复制 '+result.count+' 份素材':
    items[0].mode==='clip'?'已复制片段':items[0].mode==='frame'?'已复制当前帧':'已复制素材','success');
}
async function exportMedia(n,clip=false) {
  const item=itemRequest(n,clip?(n.clip&&!rangeOf(n)?'auto':'range'):'frame');
  if (motion(n) && !await requireFrame(n)) return;
  const suffix=clip?(kind(n)==='gif'?'.gif':'.mp4'):'.png';
  const out=await work('正在导出','export',{items:[item],suffix});
  if (!out.cancelled) toast('已导出 '+suffix.slice(1).toUpperCase(),'success');
}
async function historyDrawer() {
  const {items}=await ask('history');
  const content=el('div','cf-history');
  const checked=new Set(), thumbs=CueView.thumbnails();
  thumbs.reset(items);
  if (!items.length) content.append(el('p','','暂无本地素材'));
  for (const item of items) {
    const button=el('button','cf-history-row');
    button.setAttribute('aria-pressed','false');
    const name=item.name.replace(/^CueFrame-(\d{4})(\d\d)(\d\d)-(\d\d)(\d\d)(\d\d)-.*/, '$1.$2.$3   $4:$5:$6');
    const pic=el('div','cf-history-thumb'), desc=el('div');
    desc.append(el('strong','',name),el('small','',(item.video?'MP4':'PNG')+' · '+formatBytes(item.bytes||item.size)));
    button.append(pic,desc);button.insertAdjacentHTML('beforeend',glyph('check'));
    button.onclick=()=>{
      if (!checked.delete(item.name)) checked.add(item.name);
      button.setAttribute('aria-pressed',String(checked.has(item.name)));
    };
    content.append(button);
    thumbs.watch(pic,item);
  }
  const answer=await dialog('本地素材',content,[cancelAction,{id:'add',label:'加入画板',variant:'primary',disabled:!items.length}]);
  thumbs.stop();
  if (answer && checked.size) await addAssets(await work('正在导入','saved',{names:[...checked]}));
}
async function pasteButton(point) {
  const result=await ask('paste');
  if (!result.cancelled) return addAssets(result,point);
  toast('按 Ctrl+V 粘贴图片或链接');
}
function pasteImage(file,point) {
  const ext=({'image/gif':'.gif','image/jpeg':'.jpg','image/png':'.png','image/webp':'.webp','image/bmp':'.bmp'})[file.type];
  if (!ext || file.size>32*1024*1024) throw Error('请通过「导入」添加原始文件');
  return new Promise((resolve,reject)=>{
    const reader=new FileReader();
    reader.onload=()=>resolve(String(reader.result).split(',')[1]);
    reader.onerror=()=>reject(new Error('读取失败'));
    reader.readAsDataURL(file);
  }).then(data=>ask('image',{data,ext})).then(res=>addAssets(res,point));
}
async function inputFiles(files,point,clipboard=false) {
  if (clipboard) {
    const res=await ask('paste');
    if (!res.cancelled) return addAssets(res,point);
  }
  if (files.length && native.postMessageWithAdditionalObjects) {
    const res=await ask('drop',{}, {files});
    if (!res.cancelled) return addAssets(res,point);
  }
  for (const file of files) await pasteImage(file,point);
}
