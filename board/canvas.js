/* CueFrame • canvas.js */
// The viewport tracks a world-space center, not scaled DOM coordinates.
// This preserves pan and arbitrary zoom in portable boards, including at mixed DPI.
const viewport = () => backdrop.getBoundingClientRect();
function screenPoint(point) {
  const r=viewport(), c=state.camera;
  return {x:(point.x-c.x)*c.z+r.width/2, y:(point.y-c.y)*c.z+r.height/2};
}
function localPoint(e) {
  const v=viewport();
  return {x:e.clientX-v.left,y:e.clientY-v.top};
}
function worldPoint(p) {
  const r=viewport(),c=state.camera;
  return {x:(p.x-r.width/2)/c.z+c.x, y:(p.y-r.height/2)/c.z+c.y};
}
function worldRect() {
  const r=viewport(), c=state.camera, w=r.width/c.z,h=r.height/c.z;
  return {x:c.x-w/2, y:c.y-h/2,w,h};
}
function zoom(next,p) {
  if (state.solo) return;
  const before=p && worldPoint(p);
  state.camera.z=clamp(next,.003*naturalScale(),32*naturalScale());
  if (before) {
    const now=worldPoint(p);
    state.camera.x+=before.x-now.x; state.camera.y+=before.y-now.y;
  }
  deferDraft(); viewFrame();
}
function fit(nodes=state.nodes, allowMagnify = true) {
  if (state.solo || !backdrop.clientWidth) return;
  const v=viewport(), box=union(nodes);
  if (!box) state.camera={x:0,y:0,z:naturalScale()};
  else {
    const bottom=nodes.some(motion)?142:84;
    const z=clamp(Math.min((v.width-104)/Math.max(box.w,1),
      (v.height-bottom-38)/Math.max(box.h,1), allowMagnify?16:naturalScale()),.003,32);
    state.camera={...center(box),z};
    state.camera.y+=(bottom-38)/2/z;
  }
  viewFrame(); deferDraft();
}
function ensureVisible(n) {
  const v=viewport(), b=boxOf(n), c=state.camera, bottom=primaryMovie()?142:74;
  if (b.w>v.width-44 || b.h>v.height-bottom-22) return fit([n],false);
  // Preserve zoom and the surrounding references. A newly created title
  // just outside the viewport shouldn't recenter the entire canvas.
  c.x+=(b.x-clamp(b.x,22,v.width-22-b.w))/c.z;
  c.y+=(b.y-clamp(b.y,22,v.height-bottom-b.h))/c.z;
  viewFrame();deferDraft();
}
function place(node, box) {
  node.style.transform='translate3d('+box.x+'px,'+box.y+'px,0)';
  node.style.width=Math.max(.05,box.w)+'px';
  node.style.height=Math.max(.05,box.h)+'px';
}
const boxOf = n => ({...screenPoint(n), w:n.w*state.camera.z, h:n.h*state.camera.z});
const handles=['nw','n','ne','e','se','s','sw','w'];
function addHandles(target, cornersOnly=false) {
  for (const side of handles) {
    if (cornersOnly && side.length===1) continue;
    const h=el('i','cf-handle cf-'+side); h.dataset.side=side;
    target.append(h);
  }
}
function makeLayer(n) {
  const layer=el('div','cf-item cf-'+n.type);
  layer.dataset.id=n.id;
  layer.setAttribute('role','group');
  layer.draggable=false;
  if (n.type==='region') {
    const header=el('div','cf-region-heading');
    header.append(el('strong'),el('small')); layer.append(header); addHandles(layer);
  } else if (n.type==='note') {
    layer.append(el('div','cf-note-copy'));
  } else if (n.type==='link') {
    buildLink(n,layer);
  } else {
    const content=el('div','cf-object');
    const status=el('div','cf-asset-state');
    const caption=el('span','cf-badge');
    layer.append(content,status,caption);
    if (n.missing) {
      status.textContent='素材丢失 · 重新定位';
    } else if (motion(n)) createPlayer(n,content);
    else {
      status.hidden=true;
      const img=el('img','cf-source');
      img.alt=n.name; img.draggable=false;
      img.decoding='async';
      img.onload=()=>{
        if (/\.jpe?g$/.test(n.key)) layer.dataset.opaque='1';
        else {
          // Only stop a movie under a truly opaque overlay. A thumbnail
          // with holes must keep showing the moving reference beneath it.
          const c=el('canvas');
          c.width=Math.min(img.naturalWidth,64);c.height=Math.min(img.naturalHeight,64);
          const g=c.getContext('2d');g.drawImage(img,0,0,c.width,c.height);
          const {data}=g.getImageData(0,0,c.width,c.height);
          if (data.every((v,i)=>i%4!==3 || v===255)) layer.dataset.opaque='1';
        }
        viewFrame();
      };
      img.crossOrigin='anonymous';
      img.onerror=()=>{
        status.textContent='无法显示 · 重新定位';
        status.hidden=false;
        layer.dataset.broken='1';
      };
      img.src=mediaUrl(n.key);
      content.append(img);
    }
  }
  if (n.type!=='region') layer.append(el('span','cf-label'));
  return layer;
}
function drawNode(n,i,v) {
  const l=layers.get(n.id);
  if (!l) return;
  const selected=state.ids.has(n.id);
  const single=state.solo===n.id;
  l.hidden=!!state.solo && !single;
  if (l.hidden) return;
  let b=boxOf(n);
  if (single) {
    const z=Math.min(v.width/n.w, v.height/n.h);
    b={w:n.w*z,h:n.h*z,x:(v.width-n.w*z)/2,y:(v.height-n.h*z)/2};
  }
  if (n.type==='region') {
    // A transformed parent would trap both title and handles below media.
    // Keep its tint behind the artwork and its controls above the artwork.
    l.style.left=b.x+'px';l.style.top=b.y+'px';
    l.style.width=b.w+'px';l.style.height=b.h+'px';
  } else {
    place(l,b);
    l.style.zIndex=String(i+1);
  }
  l.classList.toggle('picked',selected && !single);
  l.classList.toggle('primary',n.id===state.primary);
  l.classList.toggle('tiny',b.w<90 || b.h<64);
  l.setAttribute('aria-label',n.name||n.text||n.title||'素材');
  l.style.setProperty('--card-tint', n.color||(n.type==='region'?'#548dec':'var(--signal)'));
  if (n.type==='region') {
    l.style.setProperty('--region-opacity',n.opacity+'%');
    l.querySelector('strong').textContent=n.text;
    l.querySelector('small').textContent=members([n]).length;
  } else {
    const label=l.querySelector('.cf-label');
    label.textContent=n.tag||'';
    label.hidden=!n.tag || single || b.w<30;
    if (n.type==='note') {
      const body=l.querySelector('.cf-note-copy');
      body.textContent=n.text;
      body.style.fontSize=clamp(b.w/15,6,72)+'px';
    } else if (n.type==='media') {
      const content=l.querySelector('.cf-object');
      content.style.transform='rotate('+n.angle+'deg) scale('+(n.flipX?-1:1)+','+(n.flipY?-1:1)+')';
      const p=players.get(n.id), badge=l.querySelector('.cf-badge');
      const gif=kind(n)==='gif';
      badge.hidden=!motion(n) || single || b.w<20;
      badge.classList.toggle('is-gif',gif);
      badge.textContent=b.w<100?(gif?'G':'V'):n.clip?(gif?'GIF 片段':'视频片段'):gif?'GIF':'视频';
      if (p) {
        const status=l.querySelector('.cf-asset-state');
        const needsIndex=n.clip && !infoOf(n) && !p.busy;
        status.textContent=p.error || (needsIndex?p.indexError||'选择片段以准备逐帧组件':
          p.proxy && !p.ready?'正在生成预览':!p.ready?'正在加载':'');
        status.hidden=!status.textContent;
      }
    } else if (n.type==='link') drawLink(n,l);
  }
}
function draw() {
  if (!state.active || state.minimized) return;
  const v=viewport(), c=state.camera, pos=screenPoint({x:0,y:0});
  const grid=clamp(24*c.z * 2 ** Math.ceil(Math.log2(.68/c.z)),16,34);
  backdrop.style.backgroundSize=grid+'px '+grid+'px';
  backdrop.style.backgroundPosition=pos.x+'px '+pos.y+'px';
  root.classList.toggle('solo',!!state.solo);
  root.classList.toggle('clean',state.clean);
  ui.empty.hidden=!!state.nodes.length || !!state.loading;
  ui.importBtn.hidden=!ui.empty.hidden;
  const ns=selected(), regions=ns.filter(n=>n.type==='region');
  const normal=ns.filter(n=>n.type!=='region');
  state.nodes.forEach((n,i)=>drawNode(n,i,v));
  ui.outline.hidden=!normal.length || !!regions.length || !!state.solo;
  if (!ui.outline.hidden) place(ui.outline,boxOf(union(normal)));
  ui.marquee.hidden=state.gesture?.mode!=='select';
  if (!ui.marquee.hidden) place(ui.marquee,boxOf(state.gesture.rect));
  ui.zoomLabel.textContent=+(100*c.z/naturalScale()).toFixed(2)+'%';
  ui.zoom.setAttribute('aria-label','画布倍率 '+ui.zoomLabel.textContent);
  ui.status.textContent=ns.length ? '已选 '+ns.length+' / '+state.nodes.length : state.nodes.length+' 项';
  ui.status.hidden=!state.nodes.length;
  ui.dirty.hidden=!state.dirty;
  ui.fileLabel.textContent=state.name||'未命名画板';
  ui.undo.disabled=!state.undo.length;
  ui.redo.disabled=!state.redo.length;
  ui.arrange.disabled=!normal.length;
  ui.regionActions.hidden=!regions.length;
  ui.canvasEdits.hidden=!!regions.length&&!primaryMovie();
  ui.copyItems.hidden=!normal.some(n=>n.type==='media'&&!n.missing);
  if (regions.length) {
    const list=movies(), playing=list.some(n=>players.get(n.id)?.play);
    ui.groupPlay.hidden=playing||!list.length;
    ui.groupPause.hidden=!playing||!list.length;
  }
  ui.save.disabled=state.loading||state.saving;
  ui.focus.disabled=!ns.length;
  ui.top.setAttribute('aria-pressed',String(state.options.top));
  updateVisibility();
  updateTimeline();
}
function beginPointer(e) {
  if (state.loading || state.gesture || e.target.closest('button,input,textarea,[role=button],.cf-welcome')) return;
  const layer=e.target.closest('.cf-item'), n=layer && get(layer.dataset.id);
  const local=localPoint(e), world=worldPoint(local), side=e.target.dataset.side;
  if (state.solo && !e.altKey) return;
  const g={pointer:e.pointerId, start:local, world, base:[...state.ids], primary:state.primary, flags:flags(e),
    target:n, moved:false};
  if (e.button===2) {
    g.mode='menu';
  } else if (e.button===1 || (e.altKey && !n && !side)) {
    g.mode='pan'; g.camera={...state.camera};
  } else if (e.button!==0) return;
  else if (side) {
    g.before=snapshot();
    g.side=side;
    if (n?.type==='region') {g.mode='reshape';g.box={...n};}
    else {
      g.mode='scale'; g.nodes=following(state.ids,false);
      g.box=union(selected()); g.orig=g.nodes.map(x=>({...x}));
    }
  } else if (n) {
    if (e.altKey && motion(n)) {
      g.mode='scrub';g.frame=n.frame;select([n.id],n.id,false);
    } else {
      const choose=g.flags!=='replace'||!state.ids.has(n.id);
      if (choose) select(combine(g.base,[n.id],g.flags,true),n.id,false);
      else state.primary=n.id;
      if (!state.ids.has(n.id)) { viewFrame();return; }
      g.mode='move'; g.before=snapshot();
      g.nodes=following(state.ids);g.orig=g.nodes.map(x=>({x:x.x,y:x.y}));
    }
  } else {
    g.mode='select';g.rect={...world,w:0,h:0};
    if (g.flags==='replace') select([]);
  }
  state.gesture=g;
  backdrop.focus({preventScroll:true});
  // Capture on the pressed item so click and double-click still identify
  // their original layer. Move and release continue bubbling to the canvas.
  g.receiver=layer || backdrop;
  g.receiver.setPointerCapture(e.pointerId);
  e.preventDefault();
  viewFrame();
}
function updatePointer(e) {
  const p=localPoint(e);
  state.mouse=worldPoint(p);
  const g=state.gesture;
  if (!g || g.pointer!==e.pointerId) return;
  const sx=p.x-g.start.x, sy=p.y-g.start.y;
  if (!g.moved && Math.hypot(sx,sy)<3) return;
  g.moved=true;
  const dx=sx/state.camera.z, dy=sy/state.camera.z;
  backdrop.dataset.drag=g.mode;
  if (g.mode==='menu') {
    endPointer(e,true);
    if (!state.screen) native.postMessage({action:'drag'});
    return;
  }
  if (g.mode==='pan') {
    state.camera.x=g.camera.x-dx;state.camera.y=g.camera.y-dy;
  } else if (g.mode==='scrub') {
    seek(g.target,g.frame+Math.round(sx/5));
  } else if (g.mode==='select') {
    g.rect={x:Math.min(g.world.x,g.world.x+dx),y:Math.min(g.world.y,g.world.y+dy),w:Math.abs(dx),h:Math.abs(dy)};
    const hits=state.nodes.filter(n=>{
      if (state.options.strict) return contains(g.rect,n);
      if (n.type==='region') return intersects(g.rect,{...n,h:Math.min(n.h,30/state.camera.z)});
      return intersects(g.rect,n);
    });
    select(combine(g.base,hits.map(n=>n.id),g.flags),hits.at(-1)?.id,false);
  } else if (g.mode==='move') {
    g.nodes.forEach((n,i)=>{n.x=g.orig[i].x+dx;n.y=g.orig[i].y+dy;});
  } else if (g.mode==='reshape') {
    const b=g.box, l=b.x,r=b.x+b.w,t=b.y,bottom=b.y+b.h;
    const minW=76/state.camera.z,minH=42/state.camera.z;
    g.target.x=g.side.includes('w') ? Math.min(l+dx,r-minW) : l;
    g.target.y=g.side.includes('n') ? Math.min(t+dy,bottom-minH) : t;
    g.target.w=(g.side.includes('e')?Math.max(l+minW,r+dx):r)-g.target.x;
    g.target.h=(g.side.includes('s')?Math.max(t+minH,bottom+dy):bottom)-g.target.y;
  } else if (g.mode==='scale') {
    const b=g.box, x=g.side.includes('w')?-1:1,y=g.side.includes('n')?-1:1;
    const f=clamp(1+(dx*x*b.w+dy*y*b.h)/(b.w*b.w+b.h*b.h),.025,50);
    transform(g.nodes,{x:b.x+(x<0?b.w:0),y:b.y+(y<0?b.h:0)},f,0,0,g.orig);
  }
  viewFrame();
}
function endPointer(e,cancel=false) {
  const g=state.gesture;
  if (!g || (e && g.pointer!==e.pointerId)) return;
  if (e && !cancel && g.mode!=='menu') updatePointer(e);
  state.gesture=null;
  delete backdrop.dataset.drag;
  if (g.receiver.hasPointerCapture(g.pointer)) g.receiver.releasePointerCapture(g.pointer);
  if (cancel) {
    if (g.before) state.nodes=g.before.nodes;
    if (g.camera) state.camera=g.camera;
    select(g.base,g.primary,false);
    reconcile();
  } else if (g.mode==='menu' && !g.moved) {
    if (g.target && !state.ids.has(g.target.id)) select([g.target.id],g.target.id);
    else if (g.target) state.primary=g.target.id;
    if (!g.target) select([]);
    contextMenu({x:e.clientX,y:e.clientY}, g.target, g.world);
  } else if (g.moved && g.before) commit(g.before);
  else if (g.mode==='pan') deferDraft();
  else if (!g.moved && g.mode==='move' && g.flags==='replace') select([g.target.id],g.target.id);
  viewFrame();
}
function canvasEvents() {
  const increment=Number(getComputedStyle(document.body).getPropertyValue('--zoom-increment'))||12.5;
  let wheelRemainder=0, lastWheel=0;
  backdrop.addEventListener('pointerdown',beginPointer);
  backdrop.addEventListener('pointermove',updatePointer);
  backdrop.addEventListener('pointerup',e=>endPointer(e));
  backdrop.addEventListener('pointercancel',e=>endPointer(e,true));
  backdrop.addEventListener('lostpointercapture',e=>endPointer(e,true));
  backdrop.addEventListener('contextmenu',e=>e.preventDefault());
  backdrop.addEventListener('dragstart',e=>e.preventDefault());
  backdrop.addEventListener('dblclick',e=>{
    const n=get(e.target.closest('.cf-item')?.dataset.id);
    if (!n || e.target.closest('button')) return;
    if (n.type==='region'||n.type==='note') run(()=>editText(n));
    else if(n.type==='media' && (n.missing||layers.get(n.id)?.dataset.broken)) run(()=>relink(n));
    else if(motion(n)) playGroup();
    else fit([n]);
  });
  backdrop.addEventListener('wheel',e=>{
    e.preventDefault();
    if (state.gesture || state.solo) return;
    const f=Math.exp(clamp(-e.deltaY * (e.deltaMode? .035 : .00165),-.55,.55));
    const ns=selected();
    if (e.ctrlKey && ns.length) {
      const box=union(ns);
      const changes=following(state.ids);
      if ((f<1 && Math.min(box.w,box.h)<2) || (f>1 && Math.max(box.w,box.h)>1e7)) return;
      edit(()=>transform(changes,center(box),f));
    } else {
      if (e.timeStamp-lastWheel>160 || wheelRemainder*e.deltaY<0) wheelRemainder=0;
      lastWheel=e.timeStamp;
      wheelRemainder+=e.deltaMode?Math.sign(e.deltaY)*100:e.deltaY;
      const ticks=Math.trunc(wheelRemainder/100);
      if (!ticks) return;
      wheelRemainder-=ticks*100;
      ui.zoomPopup?.close();
      // Gate wheel steps are percentage points. Retain sub-5% views for
      // very large boards, where one step would otherwise skip all detail.
      const percent=+(100*state.camera.z/naturalScale()).toFixed(2);
      const index=(ticks>0?Math.ceil:Math.floor)(percent/increment);
      let target=(index-ticks)*increment;
      if (percent<=5 && ticks>0) target=percent*2**(-ticks);
      else if (percent<5 && ticks<0) target=Math.min(5,percent*2**(-ticks));
      else target=Math.max(5,target);
      zoom(target*naturalScale()/100,localPoint(e));
    }
  },{passive:false});
  window.addEventListener('blur',()=>{if (state.gesture) endPointer(null,true);});
  new ResizeObserver(()=>viewFrame()).observe(backdrop);
}
