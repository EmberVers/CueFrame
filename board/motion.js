/* CueFrame • motion.js */
// Positions in the document and in native exports are one-based, inclusive,
// and always relative to the full source. UI frame numbers are clip-local.
const indexes = new Map(), proxies = new Map();
const infoOf = n => metadata.get(n?.key);
const firstOf = n => n.clip ? n.a : 1;
const lastOf = n => n.clip ? n.b : infoOf(n)?.frames || 1;
function atTime(info, f) {
  if (f > info.frames) return info.duration;
  const i = clamp(f-1,0,info.frames-1);
  return info.times ? info.times[i] : i / info.fps;
}
function frameAt(info, time) {
  if (!info.times) return clamp(Math.floor(time * info.fps + .0001)+1,1,info.frames);
  let lo=0, hi=info.times.length;
  while (lo<hi) {
    const mid=(lo+hi)>>>1;
    if (info.times[mid] <= time+.000001) lo=mid+1; else hi=mid;
  }
  return clamp(lo,1,info.frames);
}
function frameTime(n, f=n.frame) {
  const m=infoOf(n);
  if (!m) return 0;
  const t=atTime(m,f);
  return t + Math.min(.002,(atTime(m,f+1)-t)*.25);
}
function rangeOf(n) {
  if (!n || !(n.in || n.out)) return null;
  const a=n.in||firstOf(n), b=n.out||lastOf(n);
  return a < b ? [a,b] : null;
}
function setMark(n, key, value = n.frame) {
  if (!n || !infoOf(n)) return;
  n[key]=clamp(Math.round(value),firstOf(n),lastOf(n));
  if (n.in && n.out && n.in>=n.out) n.in=n.out=n[key];
}
function mark(key) {
  const n = primaryMovie();
  if (!n || !infoOf(n)) return;
  edit(()=>{
    if (key==='clear') n.in=n.out=0;
    else setMark(n,key);
  });
}
function normalizeFrames(n) {
  const info=infoOf(n);
  if (!info) return;
  if (n.clip) {
    n.a=clamp(n.a,1,info.frames);
    n.b=clamp(n.b,n.a,info.frames);
  }
  n.frame=clamp(n.frame,firstOf(n),lastOf(n));
  for (const k of ['in','out']) if (n[k]) n[k]=clamp(n[k],firstOf(n),lastOf(n));
}
function getIndex(key) {
  if (metadata.has(key)) return Promise.resolve(metadata.get(key));
  if (!indexes.has(key)) {
    const generation=state.generation;
    const request=ask('index',{key}).then(info=>{
      if (!Number.isSafeInteger(info.frames) || info.frames<1 || !(info.duration>0)) throw Error('视频帧索引无效');
      if (generation===state.generation || state.nodes.some(n=>n.key===key)) metadata.set(key,info);
      return info;
    }).finally(()=>indexes.delete(key));
    indexes.set(key,request);
  }
  return indexes.get(key);
}
function sourceSize(key) {
  return new Promise((resolve,reject)=>{
    const video=kind({type:'media',key})==='video';
    const probe=el(video?'video':'img');
    const end=(ok)=>{
      clearTimeout(timer);
      probe.onload=probe.onerror=probe.onloadedmetadata=null;
      const w=video?probe.videoWidth:probe.naturalWidth, h=video?probe.videoHeight:probe.naturalHeight;
      probe.removeAttribute('src');
      if (video) probe.load();
      if (ok && w && h) resolve({width:w,height:h}); else reject(new Error('未能读取素材尺寸'));
    };
    const timer=setTimeout(()=>end(false),12000);
    probe.onerror=()=>end(false);
    if (video) { probe.preload='metadata'; probe.muted=true; probe.onloadedmetadata=()=>end(true); }
    else probe.onload=()=>end(true);
    probe.src=mediaUrl(key);
  });
}
async function measureNodes(ns) {
  let i=0;
  async function one() {
    while (i<ns.length) {
      const n=ns[i++];
      if (n.type!=='media' || (n.w && n.h)) continue;
      let size;
      if (n.key) {
        try { size=await sourceSize(n.key); } catch {
          if (state.tools.video && motion(n)) {
            try { size=await getIndex(n.key); } catch {}
          }
        }
      }
      const w=size?.width||400,h=size?.height||240;
      n.w ||= w; n.h ||= n.w*h/w;
    }
  }
  await Promise.all(Array.from({length:Math.min(5,ns.length)},one));
}
function loadVideo(src) {
  const v=el('video','cf-source');
  v.preload='auto'; v.muted=true; v.defaultMuted=true; v.playsInline=true;
  v.disablePictureInPicture=true; v.controls=false; v.disableRemotePlayback=true;
  v.src=src;
  return v;
}
function dropVideo(v) {
  if (!v) return;
  v.onerror=null; v.onended=null; v.onloadedmetadata=null; v.onseeked=null;
  v.pause(); v.removeAttribute('src'); v.load(); v.remove();
}
function failPlayer(id, text) {
  const p=players.get(id);
  if (!p) return;
  p.error=text;
  p.play=false;
  p.busy=false;
  viewFrame();
}
async function proxyMovie(n,p) {
  if (!state.tools.video || p.proxy) throw Error('需要媒体组件才能预览');
  p.proxy=true;
  if (!proxies.has(n.key)) {
    const request=ask('render',{items:[{key:n.key,mode:'proxy'}]}).then(v=>v.asset.key).catch(e=>{
      proxies.delete(n.key);throw e;
    });
    proxies.set(n.key,request);
  }
  const key=await proxies.get(n.key);
  if (players.get(n.id)!==p) return;
  attachVideo(n,p,mediaUrl(key));
}
function positionVideo(n,p) {
  const v=p.video, m=infoOf(n);
  if (!v || v.readyState<1) return;
  if (!n.clip) {
    if (m && (!p.ready || !p.play)) v.currentTime=frameTime(n);
    p.ready=true;
    viewFrame();
    return;
  }
  // A clip is backed by its complete source. Never expose the decoder's
  // first frame or allow playback until we have sought inside the clip.
  if (!m || p.ready) return;
  normalizeFrames(n);
  v.onseeked=()=>{
    if (players.get(n.id)!==p || p.video!==v || v.seeking) return;
    if (v.currentTime<atTime(m,firstOf(n))-.00001 || v.currentTime>=atTime(m,lastOf(n)+1)) {
      failPlayer(n.id,'片段定位失败，请重新定位素材');
      return;
    }
    v.onseeked=null;
    p.ready=true;v.style.visibility='';
    viewFrame();
  };
  v.currentTime=frameTime(n);
}
function attachVideo(n,p,url) {
  dropVideo(p.video);
  const v=p.video=loadVideo(url);
  p.ready=false;
  if (n.clip) v.style.visibility='hidden';
  p.source=url;
  p.container.replaceChildren(v);
  v.onloadedmetadata=()=>{
    if (players.get(n.id)!==p) return;
    const node=get(n.id);
    if (!node) return;
    v.playbackRate=node.speed;
    positionVideo(node,p);
  };
  v.onended=()=>{
    const node=get(n.id);
    if (node && p.play) advanceEnd(node,p);
  };
  v.onerror=()=>{
    if (players.get(n.id)===p)
      proxyMovie(n,p).catch(e=>{ if (players.get(n.id)===p) failPlayer(n.id,e.message); });
  };
}
async function prepareGif(n,p) {
  if (!window.ImageDecoder) throw Error('需要 GIF 解码器');
  const response=await fetch(mediaUrl(n.key));
  if (!response.ok) throw Error('动图不可用');
  const bytes=await response.arrayBuffer();
  if (players.get(n.id)!==p) return;
  const decoder=p.decoder=new ImageDecoder({data:bytes,type:'image/gif',preferAnimation:true});
  await decoder.tracks.ready;
  if (players.get(n.id)!==p) return;
  if (!infoOf(n) && !state.tools.video) {
    const times=[], frames=decoder.tracks.selectedTrack.frameCount;
    let duration=0;
    for (let i=0;i<frames;i++) {
      const {image}=await decoder.decode({frameIndex:i});
      times.push(duration);
      duration+=Math.max(.01,(image.duration||100000)/1e6);
      image.close();
    }
    if (players.get(n.id)!==p) return;
    metadata.set(n.key,{frames,duration,times,fps:frames/duration});
  }
  p.canvas=el('canvas','cf-source');
  p.container.replaceChildren(p.canvas);
  p.ready=true;
  drawGif(p, get(n.id)?.frame || 1);
  viewFrame();
}
// Only small, playing GIFs use reduced previews. Limit the entire board to
// 24 MiB of RGBA pixels, shared by clips and keyed by original frame number.
const gifCache=new Map();
let gifPixels=0;
function clearGifCache() {
  for (const c of gifCache.values()) c.width=0;
  gifCache.clear();gifPixels=0;
}
function previewFrame(key,image) {
  const w=image.displayWidth,h=image.displayHeight;
  const ratio=Math.min(1,320/Math.max(w,h));
  const c=el('canvas');
  c.width=Math.max(1,Math.round(w*ratio));c.height=Math.max(1,Math.round(h*ratio));
  c.getContext('2d').drawImage(image,0,0,c.width,c.height);
  if (gifCache.has(key)) return gifCache.get(key);
  gifCache.set(key,c);gifPixels+=c.width*c.height;
  while (gifPixels>6*1024*1024 || gifCache.size>160) {
    const [old,img]=gifCache.entries().next().value;
    gifPixels-=img.width*img.height;img.width=0;
    gifCache.delete(old);
  }
  return c;
}
function paintGif(p,source,frame) {
  const width=source.displayWidth||source.width,height=source.displayHeight||source.height;
  if (p.canvas.width!==width || p.canvas.height!==height) {p.canvas.width=width;p.canvas.height=height;}
  const g=p.canvas.getContext('2d');
  g.clearRect(0,0,width,height);g.drawImage(source,0,0,width,height);
  p.drawn=frame;
}
function drawGif(p, frame) {
  if (!p.canvas || !p.decoder || p.failed || !p.ready) return;
  p.wanted=frame;
  if (p.decoding || p.drawn===frame) return;
  const key=p.key+'@'+frame;
  if (p.preview && gifCache.has(key)) return paintGif(p,gifCache.get(key),frame);
  p.decoding=true;
  p.decoder.decode({frameIndex:frame-1}).then(({image})=>{
    try {
      if (!p.canvas || !p.decoder || frame!==p.wanted) return;
      paintGif(p,p.preview?previewFrame(key,image):image,frame);
    } finally { image.close(); }
  }).catch(()=>{
    if (p.decoder) {
      p.failed=true;
      failPlayer(p.id,'动图帧不可用');
    }
  }).finally(()=>{
    p.decoding=false;
    if (p.decoder && p.wanted!==frame) drawGif(p,p.wanted);
  });
}
function createPlayer(n,container) {
  const p={id:n.id,key:n.key,container,play:false,busy:state.tools.video,ready:false,visible:false,clock:0};
  players.set(n.id,p);
  if (n.missing) return failPlayer(n.id,'素材已移走');
  if (state.tools.video) getIndex(n.key).then(info=>{
    if (players.get(n.id)!==p) return;
    const now=get(n.id);
    normalizeFrames(now);
    p.busy=false;
    if (p.video) positionVideo(now,p);
    if (p.canvas) drawGif(p,now.frame);
    viewFrame();
  }).catch(e=>{
    if (players.get(n.id)!==p) return;
    p.busy=false; p.indexError=e.message; viewFrame();
  });
  if (kind(n)==='gif') {
    prepareGif(n,p).catch(()=>{
      if (players.get(n.id)!==p) return;
      p.decoder?.close();p.decoder=null;
      proxyMovie(n,p).catch(e=>{ if(players.get(n.id)===p)failPlayer(n.id,e.message); });
    });
  } else attachVideo(n,p,mediaUrl(n.key));
}
function releasePlayer(id) {
  const p=players.get(id);
  if (!p) return;
  players.delete(id);dropVideo(p.video);
  p.decoder?.close();p.decoder=null;p.canvas=null;
}
function primaryMovie() {
  const n=state.solo ? get(state.solo) : current();
  if (motion(n)) return n;
  return selected().filter(motion).at(-1);
}
function movies() {
  if (state.solo) return [get(state.solo)].filter(motion);
  return following(state.ids).filter(motion);
}
function seek(n, frame, pause=true) {
  const p=players.get(n?.id), info=infoOf(n);
  if (!p || !info) return;
  n.frame=clamp(Math.round(frame),firstOf(n),lastOf(n));
  if (pause) { p.play=false; p.video?.pause(); }
  if (p.video && p.ready) p.video.currentTime=frameTime(n);
  if (p.decoder) drawGif(p,n.frame);
  p.clock=0;
  syncTime(); deferDraft(); schedulePlayback();
}
function advanceEnd(n,p) {
  if (!infoOf(n)) {
    if (!n.loop) { p.play=false;syncTime(); }
    return;
  }
  if (n.loop) seek(n,firstOf(n),false);
  else seek(n,lastOf(n));
}
function stepFrame(count) {
  const n=primaryMovie();
  if (n) seek(n, n.frame+count);
}
function playGroup(restart=false) {
  const ns=movies();
  const play=restart || !ns.some(n=>players.get(n.id)?.play);
  for (const n of ns) {
    const p=players.get(n.id);
    if (!p || p.error || (n.clip && !p.ready)) continue;
    if (infoOf(n) && (restart || (play && n.frame>=lastOf(n)))) seek(n,firstOf(n),false);
    if (restart && !infoOf(n) && p.video) p.video.currentTime=0;
    p.play=play; p.clock=0;
  }
  updateVisibility(); syncTime();viewFrame();
}
function setMovieOption(prop,value) {
  const ns=movies();
  if (!ns.length) return;
  edit(()=>{ for (const n of ns) n[prop]=value; });
  if (prop==='speed') for (const n of ns) {
    const p=players.get(n.id);
    if (p) p.clock=0;
  }
  updateVisibility();
}
function refreshPlayers() {
  for (const [id,p] of [...players]) {
    const n=get(id);
    if (!n || !motion(n)) continue;
    const play=p.play;
    releasePlayer(id); createPlayer(n,p.container);
    players.get(id).play=play;
  }
  viewFrame();
}
function updateVisibility() {
  let running=false;
  const active=visibleBoard(), view=worldRect();
  const opaque=[];
  for (let i=state.nodes.length-1;i>=0;i--) {
    const n=state.nodes[i];
    const show=active && (state.solo ? n.id===state.solo : intersects(view,n) && !opaque.some(b=>contains(b,n)));
    if (show && !n.angle && ((kind(n)==='video' && players.get(n.id)?.ready) ||
        (kind(n)==='image' && layers.get(n.id)?.dataset.opaque))) opaque.push(n);
    const p=players.get(n.id);
    if (!p) continue;
    p.visible=show;
    const playing=show && p.play && !p.error && p.ready;
    if (!playing) p.clock=0;
    if (p.canvas && show) {
      const small=!!(playing && !state.solo && Math.max(n.w,n.h)*state.camera.z*devicePixelRatio<=280);
      if (!!p.preview!==small) {
        p.preview=small;p.drawn=0;drawGif(p,n.frame);
      }
    }
    if (p.video) {
      const video=p.video;
      if (video.playbackRate!==n.speed) video.playbackRate=n.speed;
      video.loop=!!(n.loop && !n.clip);
      if (!playing) {
        if (!video.paused) video.pause();
      } else if (video.paused && !p.starting) {
        p.starting=true;
        video.play().catch(e=>{
          if (e.name!=='AbortError' && players.get(n.id)===p) {p.play=false;viewFrame();}
        }).finally(()=>{p.starting=false;});
      }
    }
    running ||= playing;
  }
  if (running) schedulePlayback();
}
let frameRequest=0;
function schedulePlayback() {
  if (!frameRequest && visibleBoard()) frameRequest=requestAnimationFrame(animate);
}
function animate(time) {
  frameRequest=0;
  if (!visibleBoard()) return;
  let again=false;
  for (const [id,p] of players) {
    if (!p.visible || !p.play || !p.ready || p.error) continue;
    const n=get(id), info=infoOf(n);
    if (!n || !info) continue;
    again=true;
    let t;
    if (p.video) {
      if (p.video.seeking) continue;
      t=p.video.currentTime;
    } else {
      if (!p.clock) { p.clock=time; p.from=atTime(info,n.frame); }
      t=p.from+(time-p.clock)*.001*n.speed;
    }
    if (t >= atTime(info,lastOf(n)+1)-.0001) {
      advanceEnd(n,p); continue;
    }
    const f=clamp(frameAt(info,t),firstOf(n),lastOf(n));
    if (n.frame!==f) {
      n.frame=f;
      if (p.canvas) drawGif(p,f);
    }
  }
  syncTime();
  if (again) schedulePlayback();
}
