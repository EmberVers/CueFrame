/* CueFrame • main.js */
let restoring;
async function restoreSession() {
  try {
    await restoreBoard(await work('正在恢复画板','restore'));
  } catch (e) {
    state.tools=await ask('capabilities');
    state.initialized=true;
    toast(e.message,'error');
  }
}
async function present(intent={}) {
  state.active=true;
  state.minimized=false;
  document.body.classList.add('in-board');
  root.hidden=false;
  backdrop.focus({preventScroll:true});
  viewFrame();
  if (!state.initialized) {
    // Repeated activation and Open With must wait on the same draft.
    restoring??=restoreSession().finally(()=>{restoring=null;});
    await restoring;
  }
  if (intent.recognized) placeRecognizedLink(intent.recognized);
  else if (intent.open) await openFile(true);
  else if (intent.history) await addAssets(await work('正在加入画板','saved',{names:[intent.history]}));
  else if (intent.quit) await exitBoard();
  viewFrame();
}
function pauseForVisibility() {
  previewOff(true);
  if (!visibleBoard()) {
    ui.menu.close();
    ui.preferences?.close();
    ui.zoomPopup?.close();
    flushDraft();
  }
  updateVisibility();
  if (visibleBoard()) viewFrame();
}
function asMessage(j) {
  if (j.event==='fullscreen' && state.active && !j.value) {
    state.solo='';state.screen=false;root.classList.remove('is-full');viewFrame();
  }
  if (j.event==='error' && state.active) toast(j.error,'error');
  if (j.event!=='board') return;
  switch(j.what) {
    case 'show': run(()=>present(j.intent));break;
    case 'hide':
      ui.toast.hide();
      state.active=false;state.clean=false;state.screen=false;state.solo='';
      root.hidden=true;root.classList.remove('is-full');
      document.body.classList.remove('in-board');pauseForVisibility();break;
    case 'maximize':
      ui.maximize.hidden=!!j.value;ui.restore.hidden=!j.value;break;
    case 'screen':
      if (!j.value) state.solo='';
      state.screen=!!j.value; root.classList.toggle('is-full',state.screen);viewFrame();break;
    case 'capturing':
      state.captureGeneration=state.generation;
      state.capturing=true;pauseForVisibility();break;
    case 'captured':
      if (Number.isSafeInteger(j.importId) && j.importId<0 && !bridgeCalls.has(j.importId)) {
        const generation=state.captureGeneration??state.generation;
        state.pending++;
        bridgeCalls.set(j.importId,{
          resolve:result=>{
            state.pending--;
            if (generation===state.generation) run(()=>addAssets(result));
          },
          reject:e=>{state.pending--;report(e);}
        });
      }
      state.capturing=false;
      if (j.warning) toast(j.warning,'error');
      pauseForVisibility();break;
    case 'progress': bridgeCalls.get(j.id)?.progress?.(j.value); break;
    case 'notice':toast(j.text);break;
    case 'result': {
      const slot=bridgeCalls.get(j.id);
      if (slot) {
        bridgeCalls.delete(j.id);
        if (j.error) slot.reject(new Error(j.error)); else slot.resolve(j.value);
      } else if (j.error) toast(j.error,'error');
      break;
    }
  }
}
const inputTarget = e=>e.target.closest?.('input,textarea,[contenteditable="true"],[role=combobox],[role=menu],dialog');
function allowBoardInput(e) {
  return visibleBoard() && !inputTarget(e) && !document.querySelector('dialog[open]') && !state.loading;
}
function onKey(e) {
  if (!allowBoardInput(e)||e.isComposing||e.defaultPrevented||e.metaKey) return;
  if (document.querySelector('.gate-menu:popover-open,.gate-popover:popover-open')) return;
  const key=e.key.toLowerCase(), mod=e.ctrlKey, shift=e.shiftKey;
  if (key==='escape' && state.gesture) {endPointer(null,true);e.preventDefault();return;}
  if (state.gesture || timeline.drag) return;
  const jump = (offset) => stepFrame(shift ? offset*10 : offset);
  let fn;
  if (mod && !e.altKey) {
    fn=({
      a:()=>select(state.nodes.map(n=>n.id)), i:shift?invertSelection:()=>importFiles(),
      n:()=>newNote(), g:()=>group(shift), s:()=>saveBoard(shift), k:newBoard, o:()=>openFile(),
      z:()=>stepEdit(shift), y:()=>stepEdit(true), c:()=>copySelected(shift?'frame':'auto')
    })[key];
  } else if (e.altKey) {
    if (key==='x') fn=()=>mark('clear');
  } else if (key===' ') fn=()=>playGroup(shift);
  else if (key==='arrowleft'||key===',') fn=()=>jump(-1);
  else if (key==='arrowright'||key==='.') fn=()=>jump(1);
  else if (key==='home' || key==='end') fn=()=>{
    const n=primaryMovie(); if(n) seek(n,key==='home'?firstOf(n):lastOf(n));
  };
  else if (key==='['||key==='【') fn=()=>mark('in');
  else if (key===']'||key==='】') fn=()=>mark('out');
  else if (key==='escape') fn=()=>{
    if (state.screen) toggleScreen(false);
    else if (state.clean) {state.clean=false;viewFrame();}
    else select([]);
  };
  else fn=({
    f1:help,f2:()=>editText(current()),f11:()=>toggleScreen(),
    tab:()=>{state.clean=!state.clean;viewFrame();},
    a:()=>fit(),f:()=>selected().length && fit(selected()),c:()=>newRegion(),
    k:()=>extract(),s:()=>extract(shift),delete:removeSelected,
    '0':()=>zoom(naturalScale())
  })[key];
  if (typeof fn!=='function' || Object.hasOwn(Object.prototype,key)) return;
  e.preventDefault();e.stopPropagation();
  if (!e.repeat || ['arrowleft','arrowright',',','.'].includes(key)) run(fn);
}
function setupEvents() {
  ui.busyText=el('span');
  ui.cancelJob=action('取消任务','close','',()=>{});
  ui.busy.append(ui.busyText,ui.cancelJob);
  native.addEventListener('message',e=>asMessage(e.data));
  document.addEventListener('visibilitychange',pauseForVisibility);
  window.addEventListener('keydown',onKey,true);
  window.addEventListener('paste',e=>{
    if (!allowBoardInput(e)) return;
    const files=[...e.clipboardData.files], links=e.clipboardData.getData('text/plain');
    e.preventDefault();
    if (!files.length && urlsFrom(links).length) addLinks(links);
    else run(()=>inputFiles(files,null,true));
  });
  window.addEventListener('dragover',e=>{
    if (!visibleBoard()) return;
    e.preventDefault();
    e.dataTransfer.dropEffect='copy';
    root.classList.add('dropping');
  });
  window.addEventListener('dragleave',e=>{if(!e.relatedTarget)root.classList.remove('dropping');});
  window.addEventListener('drop',e=>{
    root.classList.remove('dropping');
    if (!visibleBoard()) return;
    e.preventDefault();
    if (!allowBoardInput(e)) return;
    const files=[...e.dataTransfer.files],point=worldPoint(localPoint(e));
    if (!files.length) addLinks(e.dataTransfer.getData('text/uri-list')||e.dataTransfer.getData('text/plain'),point);
    else run(()=>inputFiles(files,point));
  });
}
setupShell();
setupEvents();
