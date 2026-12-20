const linkTasks = new Map();
function urlsFrom(s) {
  const seen=new Set();
  for (const match of s.matchAll(/https?:\/\/[^\s<>"'，。！【】、]+/gi)) {
    try {
      const url=new URL(match[0].replace(/[.,!\]）》）]+$/g,''));
      if (!url.username && !url.password && url.href.length<8192) seen.add(url.href);
    } catch {}
    if (seen.size>=20) break;
  }
  return [...seen];
}
function site(url) {
  try { return new URL(url).hostname.replace(/^www\./,''); } catch { return '链接'; }
}
async function inputUrl(point) {
  const text=await textDialog('添加视频链接','网址或分享内容','',true,'粘贴公开的视频网址或分享内容');
  if (text) addLinks(text,point);
}
function addLinks(value,point) {
  const urls=urlsFrom(value);
  if (!urls.length) {toast('未找到公开的视频链接');return;}
  const z=state.camera.z, origin=point||{x:state.camera.x-170/z,y:state.camera.y-92/z};
  const nodes=urls.map(url=>makeNode({type:'link',url,title:site(url),w:352/z,h:184/z}));
  layoutGrid(nodes,origin,undefined,24/z);
  add(nodes);
  if (nodes.length>1) fit(nodes,false);else ensureVisible(nodes[0]);
  if (state.tools.links) nodes.forEach(n=>run(()=>probe(n)));
}
function applyMetadata(n,job,res) {
  n.title=text(res.title)||site(n.url);
  job.heights=res.heights;
  job.merge=res.merge||[];
  job.message=res.heights.length ? res.heights.length+' 种清晰度' : '原始媒体';
}
// The desktop has already checked the URL. Reuse that result, including
// formats, without starting a second request or a download.
function placeRecognizedLink(card) {
  if (!state.active || state.loading || state.saving || state.gesture || document.querySelector('dialog[open]')) {
    toast('请先完成画板上的操作，再识别链接');return;
  }
  const url=card.url;
  state.tools.links=true;
  state.solo='';state.clean=false;
  let node=state.nodes.find(n=>n.type==='link' && n.url===url);
  if (node && linkTasks.get(node.id)?.request) {
    select([node.id],node.id,false);ensureVisible(node);return;
  }
  const job={};
  if (node) {
    const title=node.title;
    applyMetadata(node,job,card);
    if (title!==node.title) markDirty();
    select([node.id],node.id,false);
  } else {
    const c=state.camera,z=c.z;
    const box=union(state.nodes.filter(n=>n.type!=='region'));
    node=makeNode({type:'link',url,w:352/z,h:184/z,
      x:box?box.x+box.w+24/z:c.x-176/z,y:box?box.y:c.y-92/z});
    applyMetadata(node,job,card);
    add([node]);
  }
  linkTasks.set(node.id,job);
  ensureVisible(node);viewFrame();
}
async function copyLink(n) {
  if (n.url) { await navigator.clipboard.writeText(n.url);toast('已复制网址','success'); }
}
function cancelLink(id) {
  const job=linkTasks.get(id);
  if (job?.request) post('cancel',{task:job.request.id});
  linkTasks.delete(id);
}
function buildLink(n,layer) {
  const link=el('div','cf-link-body'), meta=el('div','cf-link-site'), heading=el('strong');
  meta.innerHTML=glyph('link');
  meta.append(el('span','',site(n.url)));
  const detail=el('span','cf-link-detail');
  const progress=el('div','cf-link-progress');progress.append(el('i'));
  const refresh=action('重新解析','reset','',()=>probe(get(n.id),true));
  const open=action('在浏览器打开','external','',()=>post('external',{url:get(n.id).url}));
  const choose=el('span');
  const row=el('div','cf-row');row.append(choose,refresh,open);
  link.append(meta,heading,detail,progress,row);
  layer.append(link);
  layer.linkView={heading,detail,progress,choose,refresh,link,open};
}
function drawLink(n,layer) {
  const task=linkTasks.get(n.id)||{};
  const {heading,detail,progress,choose,refresh,link}=layer.linkView;
  heading.textContent=n.title||site(n.url);
  detail.textContent=task.message||site(n.url);
  progress.hidden=!task.request;
  progress.firstChild.style.width=clamp((task.ratio||0)*100,0,100)+'%';
  const label=task.request?'取消':task.heights?'选择清晰度并下载':state.tools.links?'解析视频':'准备链接组件';
  if (choose.dataset.label!==label) {
    const b=word(label,task.request?'close':'download',button=>{
      const entry=linkTasks.get(n.id), node=get(n.id);
      if (entry?.request) return post('cancel',{task:entry.request.id});
      if (!entry?.heights) return probe(node,true);
      const heights=entry.heights.length?entry.heights:[0];
      menu(button,heights.map(h=>menuItem((h?h+'p':'原始清晰度')+' · 下载','download','',()=>download(node,h))));
    });
    b.dataset.label=label;choose.destroy?.();choose.replaceWith(b);layer.linkView.choose=b;
  }
  refresh.hidden=!!task.request;
  const scale=Math.min(n.w*state.camera.z/336,n.h*state.camera.z/174,1.8);
  link.style.transform='translate(-50%,-50%) scale('+scale+')';
}
async function probe(n,manual=false) {
  if (!n || linkTasks.get(n.id)?.request) return;
  if (!state.tools.links && (!manual || !await prepare('links'))) return;
  const request=ask('probe',{url:n.url});
  const job={request,message:'正在读取视频信息…'};
  linkTasks.set(n.id,job);viewFrame();
  try {
    const res=await request;
    if (job!==linkTasks.get(n.id) || !get(n.id)) return;
    applyMetadata(get(n.id),job,res);
    markDirty();
  } catch (e) { job.message=e.message; }
  finally {job.request=null;viewFrame();}
}
async function download(n,height) {
  const job=linkTasks.get(n.id);
  if (!job || job.request) return;
  if (job.merge?.includes(height) && !state.tools.video && !await prepare('video')) return;
  if (linkTasks.get(n.id)!==job || !get(n.id)) return;
  job.message='正在连接…';
  const request=job.request=ask('download',{url:n.url,height},{progress:p=>{
    const label=({video:'视频',audio:'音频',merge:'合并'})[p.phase]||'下载';
    const size=formatBytes(p.done)+(p.total>0?' / '+formatBytes(p.total):'');
    const speed=p.speed>0?formatBytes(p.speed)+'/s':'';
    const eta=p.eta>0?'约 '+Math.ceil(p.eta)+' 秒':'';
    job.ratio=p.total?p.done/p.total:0;
    job.message=[label,size,speed,eta].filter(Boolean).join(' · ')||'等待中';
    viewFrame();
  }});
  viewFrame();
  try {
    const {asset}=await request;
    const live=get(n.id);
    if (!live || linkTasks.get(n.id)!==job) return;
    const next=makeNode({...live,...asset,type:'media',name:live.title||asset.name});
    // Replace at the same canvas position, respecting the video's aspect ratio.
    let size;
    try { size=await sourceSize(next.key); } catch {}
    if (size) {
      const w=state.options.native?size.width:live.w;
      next.w=w;next.h=w*size.height/size.width;
    }
    if (linkTasks.get(n.id)!==job || !get(n.id)) return;
    next.x=get(n.id).x;next.y=get(n.id).y;
    edit(()=>{state.nodes[state.nodes.indexOf(get(n.id))]=next;});
    const p=players.get(next.id);if(p)p.play=state.options.autoplay;
    linkTasks.delete(n.id);
    if (state.ids.has(next.id)) ensureVisible(next);
    toast('视频已加入画板','success');
  } catch (e) { job.message=e.message; }
  finally {job.request=null;viewFrame();}
}
