/* CueFrame • core.js */
// Loaded once by the desktop WebView. The embedded assistant never gets board files or a message bridge.
const native = window.chrome.webview;
const el = (tag, cls, text) => {
  const n = document.createElement(tag);
  if (cls) n.className = cls;
  if (text != null) n.textContent = text;
  return n;
};
const glyph = name => CueView.glyph(name);
const uid = () => crypto.randomUUID().replaceAll('-', '');
const clamp = (v, a, b) => Math.max(a, Math.min(b, v));
const number = (n, fallback = 0, max = 1e8) => typeof n === 'number' && Number.isFinite(n) ? clamp(n, -max, max) : fallback;
const text = (s, len = 256) => typeof s === 'string' ? s.slice(0, len) : '';
const hex = (c, fallback = '') => typeof c === 'string' && /^#[a-f0-9]{6}$/i.test(c) ? c : fallback;
const imageKey = k => typeof k === 'string' && /^[0-9a-f]{64}\.(png|jpe?g|webp|avif|bmp|tiff?|gif|mp4|m4v|mov|webm|mkv|avi|wmv|mpeg|mpg|m2ts|flv)$/.test(k);
const mediaUrl = k => imageKey(k) ? 'https://board.cueframe.invalid/' + k : '';
const kind = n => n?.type !== 'media' ? n?.type : /\.gif$/.test(n.key) ? 'gif' :
  /\.(png|jpe?g|webp|avif|bmp|tiff?)$/.test(n.key) ? 'image' : 'video';
const motion = n => !!n && !n.missing && (kind(n) === 'video' || kind(n) === 'gif');
const freshOptions = () => ({native: true, autoplay: true, strict: false, top: false});
const naturalScale = () => 1 / window.devicePixelRatio;
const state = {
  nodes: [], camera: {x: 0, y: 0, z: naturalScale()}, options: freshOptions(),
  ids: new Set(), primary: '', undo: [], redo: [], dirty: false, rev: 0,
  name: '', saved: false, active: false, minimized: false, capturing: false, loading: false,
  saving: false, screen: false, solo: '', clean: false, initialized: false,
  mouse: null, gesture: null, tools: {}, generation: 0, pending: 0
};
const root = el('main', 'cf-board');
root.id = 'refBoard';
root.hidden = true;
root.setAttribute('aria-label', '参考画板');
const backdrop = el('div', 'cf-viewport');
backdrop.tabIndex = 0;
backdrop.setAttribute('role', 'application');
backdrop.setAttribute('aria-label', '画布');
const plane = el('div', 'cf-world');
const adorn = el('div', 'cf-adorn');
const layers = new Map(), players = new Map(), metadata = new Map();
const ui = {};
const bridgeCalls = new Map();
let serial = 0, draftTimer = 0, repaint = 0;
const post = (op, args = {}) => native.postMessage({action: 'board', op, ...args});
function ask(op, args = {}, opts = {}) {
  const id = ++serial;
  const promise = new Promise((resolve, reject) => {
    bridgeCalls.set(id, {resolve, reject, progress: opts.progress});
    const message = {action: 'board', op, id, ...args};
    try {
      if (opts.files) native.postMessageWithAdditionalObjects(message, opts.files);
      else native.postMessage(message);
    } catch (error) {
      bridgeCalls.delete(id);
      reject(error);
    }
  });
  promise.id = id;
  return promise;
}
function report(err) {
  const message = err?.message || String(err);
  if (message && message !== '已取消') toast(message, 'error');
}
function run(fn) {
  try { return Promise.resolve(fn()).catch(report); } catch (e) { report(e); }
}
const get = id => state.nodes.find(n => n.id === id);
const current = () => get(state.primary);
const selected = () => state.nodes.filter(n => state.ids.has(n.id));
const visibleBoard = () => state.active && !state.minimized && !state.capturing && !document.hidden;
const photo = () => ({v: 1, nodes: state.nodes, camera: state.camera, options: state.options});
function deferDraft() {
  clearTimeout(draftTimer);
  if (state.initialized && !state.loading) draftTimer = setTimeout(() => flushDraft(), 360);
}
function flushDraft(reset = false) {
  clearTimeout(draftTimer);
  if (!state.initialized || state.loading) return;
  post('draft', {doc: photo(), dirty: state.dirty, reset});
}
function markDirty() {
  if (!state.dirty) post('dirty');
  state.dirty = true;
  state.rev++;
  deferDraft();
}
function viewFrame() {
  if (!repaint) repaint = requestAnimationFrame(() => { repaint = 0; draw(); });
}
function makeNode(raw) {
  const type = ['media','note','region','link'].includes(raw.type) ? raw.type : 'note';
  const n = {
    type, id: text(raw.id, 128) || uid(), x: number(raw.x), y: number(raw.y),
    w: Math.max(0, number(raw.w)), h: Math.max(0, number(raw.h)),
    tag: text(raw.tag), color: hex(raw.color), group: text(raw.group, 128)
  };
  if (type === 'region' || type === 'note') {
    n.text = text(raw.text, 16000);
    n.w ||= type === 'region' ? 480 : 224;
    n.h ||= type === 'region' ? 300 : 146;
    if (type === 'region') {
      n.opacity = clamp(number(raw.opacity, 18), 0, 80);
      n.text ||= '注释框';
    } else n.owner = text(raw.owner,128);
  } else if (type === 'link') {
    n.url = text(raw.url, 8192);
    n.title = text(raw.title) || text(raw.name) || '视频链接';
    n.w ||= 340; n.h ||= 184;
  } else {
    n.name = text(raw.name) || '素材';
    n.key = imageKey(raw.key) ? raw.key : '';
    n.missing = !n.key || !!raw.missing;
    n.angle = number(raw.angle) % 360; n.flipX = !!raw.flipX; n.flipY = !!raw.flipY;
    n.frame = Math.max(1, Math.floor(number(raw.frame, 1)));
    n.loop = raw.loop !== false;
    n.speed = clamp(number(raw.speed, 1), .1, 4);
    n.a = Math.max(1, Math.floor(number(raw.a, 1)));
    n.b = Math.max(0, Math.floor(number(raw.b)));
    n.clip = !!raw.clip && n.b >= n.a;
    if (!n.clip) { n.a = 1; n.b = 0; }
    else n.frame=clamp(n.frame,n.a,n.b);
    for (const k of ['in','out']) n[k] = Math.max(0, Math.floor(number(raw[k])));
  }
  return n;
}
function snapshot() {
  return {nodes: structuredClone(state.nodes), ids: [...state.ids], primary: state.primary};
}
function commit(before) {
  state.undo.push(before);
  if (state.undo.length > 50) state.undo.shift();
  state.redo = [];
  markDirty();
  reconcile();
}
function edit(fn) {
  if (state.loading) return;
  const before = snapshot();
  if (fn() !== false) commit(before);
}
function stepEdit(redo = false) {
  if (state.gesture || state.loading) return;
  const from = redo ? state.redo : state.undo, to = redo ? state.undo : state.redo;
  if (!from.length) return;
  to.push(snapshot());
  const saved = from.pop(), last = new Map(state.nodes.map(n => [n.id,n]));
  for (const n of saved.nodes) {
    const cur = last.get(n.id);
    if (motion(n) && cur?.key === n.key) n.frame = cur.frame;
  }
  state.nodes = saved.nodes;
  state.ids = new Set(saved.ids);
  state.primary = saved.primary;
  markDirty();
  reconcile();
}
function contains(a,b) {
  return b.x >= a.x && b.y >= a.y && b.x + b.w <= a.x + a.w && b.y + b.h <= a.y + a.h;
}
const intersects = (a,b) => b.x < a.x + a.w && b.y < a.y + a.h && b.x + b.w > a.x && b.y + b.h > a.y;
function union(ns) {
  if (!ns.length) return null;
  const x = Math.min(...ns.map(n=>n.x)), y = Math.min(...ns.map(n=>n.y));
  return {x, y, w: Math.max(...ns.map(n=>n.x+n.w))-x, h: Math.max(...ns.map(n=>n.y+n.h))-y};
}
const center = box => ({x: box.x + box.w / 2, y: box.y + box.h / 2});
function groupIds(ids) {
  const out = new Set(ids);
  const groups = new Set(state.nodes.filter(n=>out.has(n.id) && n.group).map(n=>n.group));
  for (const n of state.nodes) if (n.group && groups.has(n.group)) out.add(n.id);
  return out;
}
function members(regions) {
  return state.nodes.filter(n=>n.type!=='region' && regions.some(r=>contains(r,n)));
}
function following(ids, withRegions = true) {
  const out = new Set(ids);
  if (withRegions) {
    const regions = state.nodes.filter(n=>n.type==='region' && out.has(n.id));
    for (const n of members(regions)) out.add(n.id);
  }
  for (const n of state.nodes) if (n.owner && out.has(n.owner)) out.add(n.id);
  return state.nodes.filter(n=>out.has(n.id));
}
function select(ids, primary, groups = true) {
  state.ids = groups ? groupIds(ids) : new Set(ids);
  state.primary = state.ids.has(primary) ? primary : [...state.ids].at(-1) || '';
  viewFrame();
}
function flags(e) {
  return e.shiftKey && e.ctrlKey ? 'remove' : e.ctrlKey ? 'toggle' : e.shiftKey ? 'add' : 'replace';
}
function combine(base, ids, mode, click = false) {
  const values = groupIds(ids);
  const out = new Set(mode === 'replace' ? [] : base);
  for (const id of values) {
    if (mode === 'remove' || ((mode === 'toggle' || (click && mode === 'add')) && out.has(id))) out.delete(id);
    else out.add(id);
  }
  return out;
}
function reconcile() {
  const live = new Set(state.nodes.map(n=>n.id));
  for (const [id,layer] of layers) if (!live.has(id)) {
    layer.remove(); layers.delete(id);
    releasePlayer(id);
    cancelLink(id);
  }
  for (const id of state.ids) if (!live.has(id)) state.ids.delete(id);
  if (!state.ids.has(state.primary)) state.primary = [...state.ids].at(-1) || '';
  if (state.solo && !live.has(state.solo)) toggleScreen(false);
  for (const node of state.nodes) {
    const old = layers.get(node.id);
    if (!old || old.dataset.identity !== (node.key || node.type)) {
      old?.remove(); releasePlayer(node.id);
      const next = makeLayer(node);
      next.dataset.identity = node.key || node.type;
      layers.set(node.id, next);
      plane.append(next);
    }
  }
  viewFrame();
}
function removeSelected() {
  const choice = selected();
  if (!choice.length) return;
  const frames = choice.filter(n => n.type === 'region');
  const deleted = new Set((frames.length ? frames : choice).map(n=>n.id));
  edit(()=>{
    state.nodes = state.nodes.filter(n=>!deleted.has(n.id));
    for (const n of state.nodes) if (deleted.has(n.owner)) n.owner = '';
    select([]);
  });
}
function group(unmake = false) {
  const ns = selected().filter(n=>n.type !== 'region');
  if (ns.length < (unmake ? 1 : 2)) return;
  const key = unmake ? '' : uid();
  edit(()=>{
    for (const n of ns) {
      n.group=key;
      if (unmake && n.type==='note') n.owner='';
    }
  });
}
function transform(ns, box, factor, dx = 0, dy = 0, saved = ns) {
  for (let i=0;i<ns.length;i++) {
    const n=ns[i], old=saved[i];
    n.x=box.x + (old.x-box.x)*factor + dx;
    n.y=box.y + (old.y-box.y)*factor + dy;
    n.w=old.w*factor;
    n.h=old.h*factor;
  }
  viewFrame();
}
function layoutGrid(ns, start, cols = Math.ceil(Math.sqrt(ns.length)), gap = 28) {
  let x=start.x, y=start.y, h=0;
  ns.forEach((n,i)=>{
    if (i && !(i % cols)) { x=start.x; y+=h+gap; h=0; }
    n.x=x; n.y=y; x+=n.w+gap; h=Math.max(h,n.h);
  });
}
function arrange(how) {
  const ns=selected().filter(n=>n.type!=='region' && (!n.owner || !state.ids.has(n.owner)));
  if (!ns.length) return;
  edit(()=>{
    if (how==='front' || how==='back') {
      const top=state.nodes.filter(n=>state.ids.has(n.id));
      const rest=state.nodes.filter(n=>!state.ids.has(n.id));
      state.nodes = how==='front' ? rest.concat(top) : top.concat(rest);
      return;
    }
    const before=new Map(ns.map(n=>[n.id,{x:n.x,y:n.y}]));
    const box=union(ns);
    if (['grid','row','column'].includes(how)) layoutGrid(ns,box,how==='column'?1:how==='row'?ns.length:undefined);
    else for (const n of ns) {
      if (how==='left') n.x=box.x;
      if (how==='top') n.y=box.y;
      if (how==='right') n.x=box.x+box.w-n.w;
      if (how==='bottom') n.y=box.y+box.h-n.h;
      if (how==='centerX') n.x=box.x+(box.w-n.w)/2;
      if (how==='centerY') n.y=box.y+(box.h-n.h)/2;
    }
    for (const n of state.nodes) if (n.owner && before.has(n.owner)) {
      const prev=before.get(n.owner), owner=get(n.owner);
      n.x+=owner.x-prev.x; n.y+=owner.y-prev.y;
    }
  });
  fit(ns);
}
function add(nodes, primary) {
  if (!nodes.length) return;
  if (nodes.length+state.nodes.length>4096) throw new Error('画板最多容纳 4096 项');
  edit(()=>{
    state.nodes.push(...nodes);
    select(nodes.map(n=>n.id),primary);
  });
}
function nextPlace(n) {
  const gap = 20 / state.camera.z;
  const box = {x: n.x+n.w+gap,y: n.y,w:n.w,h:n.h};
  const others=state.nodes.filter(x=>x.type!=='region'&&x.y<box.y+box.h&&x.y+x.h>box.y).sort((a,b)=>a.x-b.x);
  for (const other of others) if (intersects(box,other)) box.x=other.x+other.w+gap;
  return box;
}
