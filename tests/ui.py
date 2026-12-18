"""Exercise the packaged web frontend with synthetic desktop and MCP bridges."""
from pathlib import Path
import json, subprocess, sys
from playwright.sync_api import sync_playwright
base=Path(__file__).resolve().parents[1]
plugin=base/'plugin'
out=base/'build'/'ui'
out.mkdir(parents=True,exist_ok=True)
url=(plugin/'ui'/'Index.html').as_uri()
def native(page):
    page.add_init_script("""
    window.messages=[];
    let feedback,selectionReplies=0;
    window.chrome ||= {};
    window.chrome.webview={addEventListener:(_,f)=>{feedback=f;window.recv=data=>f({data})},
        postMessage:j=>{messages.push(j);
        if(j.action==='selectionChoice')document.documentElement.dataset.selectionReplies=String(++selectionReplies);
        if(j.action==='ready')window.recv({event:'init',settings:{},devices:[{name:'测试麦克风',id:'demo'}],mode:'home',link:'demo'});}};
    """)
    page.goto(url)
    assert page.evaluate('messages[0].action')=='ready'
    assert page.locator('#titlebar h1').inner_text()=='CueFrame'
    page.screenshot(path=out/'home.png')
    for reply,decision in enumerate(['cancel','escape','discard'],1):
        page.evaluate("recv({event:'selectionPending'});recv({event:'selectionPending'})")
        dialog=page.locator('#pendingSelection')
        assert dialog.is_visible() and page.locator('dialog[open]').count()==1
        if decision=='escape':
            page.keyboard.press('Escape')
        else:
            if decision=='cancel':
                page.screenshot(path=out/'recover.png')
            dialog.get_by_role('button',name='放弃选区' if decision=='discard' else '继续标注').click()
        # Wait on the actual bridge reply without compiling a predicate in the CSP-protected page.
        page.locator(f'html[data-selection-replies="{reply}"]').wait_for(state='attached',timeout=5000)
        dialog.wait_for(state='hidden',timeout=5000)
        assert page.evaluate('messages.at(-1)')=={'action':'selectionChoice','discard':decision=='discard'}
        page.evaluate('messages.push({action:"checked"})')
    assert page.evaluate("messages.filter(x=>x.action==='selectionChoice').length")==3
    assert not page.evaluate("messages.some(x=>['capture','discard','test'].includes(x.action))")
    page.get_by_role('radio',name='60',exact=True).click()
    page.locator('input[data-key=system]').check()
    page.get_by_role('button',name='录屏讲解').click()
    cfg=page.evaluate("messages.at(-1)")
    assert cfg['action']=='capture' and cfg['settings']['fps']==60 and cfg['settings']['system'] and cfg['video']
    assert page.get_by_role('radio',name='快捷键').count()==0 and not page.get_by_role('button',name='快捷键').count()
    page.locator('#checkMic').click()
    page.evaluate("recv({event:'level',duration:1,input:0.01,out:0.2})")
    assert page.locator('#checkMic').inner_text().startswith('结束')
    assert page.locator('#compactBtn,#exitBtn').count()==0
    assert page.locator('#titlebar button.native').count()==1
    assert page.locator('#minBtn').is_enabled() and page.locator('#minBtn').is_visible()
    page.locator('#minBtn').click()
    assert page.evaluate('messages.at(-1).action')=='minimize'
    page.evaluate("recv({event:'compact',value:true})")
    assert page.locator('#bubble').is_visible() and not page.locator('#studio').is_visible()
    expand=page.get_by_role('button',name='展开面板',exact=True)
    assert expand.get_attribute('aria-label')=='展开面板' and not expand.get_attribute('title')
    assert expand.evaluate("""button=>{
        const icon=document.createElement('template')
        icon.innerHTML=Gate.icon('fit')
        return button.querySelector('svg').isEqualNode(icon.content.firstElementChild)
    }""")
    expand.click()
    assert page.evaluate('messages.at(-1)')=={'action':'compact','value':False}
    page.evaluate("recv({event:'compact',value:false})")
    page.locator('#checkMic').click()
    assert page.evaluate('messages.at(-1).action')=='finishTest'
    page.evaluate("recv({event:'audition',duration:1.02,heard:true,max:0.01,peak:0.2,suggest:17})")
    assert page.locator('#rawPlay').is_visible() and page.locator('#processedPlay').is_visible()
    page.screenshot(path=out/'audition.png',full_page=True)
    page.locator('#applyGain').click()
    assert page.evaluate('messages.at(-2).settings.gain')==17
    page.locator('#settingsBtn').click()
    page.screenshot(path=out/'prefs.png',full_page=True)
    assert page.get_by_role('radio',name='快捷键').count()==1 and not page.get_by_role('button',name='快捷键').count()
    page.get_by_role('radio',name='快捷键').click()
    page.locator('#idleKeys [aria-pressed]').first.click()
    assert page.evaluate('messages.at(-1).action')=='listenKeys'
    before=page.evaluate("messages.filter(m=>m.action==='capture').length")
    page.evaluate("recv({event:'shortcut',video:true})")
    assert page.evaluate("messages.filter(m=>m.action==='capture').length")==before
    page.keyboard.press('Control+Alt+J')
    assert page.evaluate('messages.at(-1).vk')==74
    page.evaluate("""recv({event:'bindings',keys:[{vk:74,label:'Ctrl+Alt+J'}],scope:'launcher'});
        recv({event:'error',error:'快捷键已被占用'})""")
    assert page.locator('#shotKey').inner_text()=='PNG'
    assert '独立窗口' in page.locator('#keyScope').inner_text()
    assert page.locator('#notice').is_visible()
    page.get_by_role('radio',name='声音').click()
    assert page.locator('#permission').is_hidden() and page.locator('#notice').is_hidden()
    page.locator('#backBtn').click()
    assert not page.locator("#home").is_hidden()
    page.set_viewport_size({'width':330,'height':560})
    # Narrow home with a linked panel.
    assert page.evaluate('document.documentElement.scrollWidth<=innerWidth')
    page.screenshot(path=out/'narrow.png')
    page.locator('#dismissTest').click()
    page.evaluate("""recv({event:'bindings',keys:[{vk:134,label:'Ctrl+Shift+Alt+F23'},
        {vk:135,label:'Ctrl+Shift+Alt+F24'}]})""")
    for w in (330,350,381,414):
        page.set_viewport_size({'width':w,'height':452})
        assert page.evaluate("""[...document.querySelectorAll('.main-action span')].every(
            e=>e.getBoundingClientRect().right+6<=e.parentElement.getBoundingClientRect().right &&
            e.getBoundingClientRect().bottom<=e.parentElement.getBoundingClientRect().bottom)""")
        page.screenshot(path=out/f'long{w}.png')
    page.evaluate("recv({event:'toast',text:'合成提示'});recv({event:'compact',value:true})")
    assert page.locator('#toast').is_hidden()
    page.evaluate("recv({event:'toast',text:'收起后提示'})")
    assert page.locator('#toast').is_hidden()
    page.set_viewport_size({'width':133,'height':37})
    assert page.evaluate("""[...document.querySelectorAll('#bubble button,#drag')].every(el=>{
        const r=el.getBoundingClientRect()
        return r.x>=0&&r.right<=innerWidth&&r.top>=0&&r.bottom<=innerHeight&&r.height>=25&&r.width>=15
    })""")
    page.locator('#bubble [data-act=video]').hover()
    page.wait_for_timeout(150)
    assert not page.evaluate("messages.some(m=>m.action==='bubbleTip'&&m.label)")
    page.wait_for_timeout(400)
    hint=page.evaluate('messages.at(-1)')
    assert hint['action']=='bubbleTip' and hint['label']=='录屏讲解' and 0<hint['anchor']<.5
    assert not page.locator('[role=tooltip]:visible').count()
    page.keyboard.press('Escape')
    assert page.evaluate('messages.at(-1)')=={'action':'bubbleTip'}
    assert page.locator('#bubble').is_visible()
    page.screenshot(path=out/'bubble.png')
    page.locator('#bubble [data-act=shot]').click()
    assert page.evaluate("messages.at(-1).action==='capture'&&!messages.at(-1).video")
    page.locator('#bubble [data-act=video]').click()
    assert page.evaluate("messages.at(-1).action==='capture'&&messages.at(-1).video")
    page.evaluate("recv({event:'devices',devices:[]})")
    page.locator('#bubble [data-act=video]').click()
    assert page.evaluate("messages.at(-1)") == {'action':'compact','value':False}
    page.evaluate("recv({event:'compact',value:false})")
    assert page.locator('#notice').is_visible() and page.locator('#audioTab').is_visible()
    page.close()
def updates(page):
    page.set_default_timeout(3000)
    page.add_init_script("""
    window.messages=[];
    window.chrome ||= {};
    window.chrome.webview={addEventListener:(_,f)=>{window.recv=data=>f({data})},
      postMessage:j=>{messages.push(j);
        if(j.action==='ready')recv({event:'init',version:'0.5.0',settings:{},devices:[],mode:'home'})}}
    """)
    page.goto(url)
    def status(phase,version='',percent=0,error='',local=False):
        page.evaluate("event=>recv(event)",dict(event='update',phase=phase,available=version,
                                                automatic=True,progress=percent,error=error,local=local,development=local))
    status('idle')
    page.locator('#settingsBtn').click()
    page.get_by_role('radio',name='更新',exact=True).click()
    page.get_by_role('button',name='检查更新',exact=True).click()
    assert page.evaluate("messages.at(-1)")=={'action':'checkUpdate'}
    status('checking')
    assert page.locator('#updateAction').is_disabled()
    status('failed',error='连接 GitHub 失败，请稍后重试')
    assert 'GitHub' in page.locator('#updateStatus').inner_text()
    status('current')
    assert page.locator('#updateStatus').inner_text()=='已是最新版本'
    page.locator('#autoUpdate').click()
    assert page.evaluate('messages.at(-1)')==dict(action='automaticUpdates',value=False)
    for width in (330,350,414):
        page.set_viewport_size({'width':width,'height':452})
        status('available','0.5.1')
        assert page.evaluate("document.documentElement.scrollWidth<=innerWidth")
    page.screenshot(path=out/'settings-update.png')
    assert page.locator('#localChannel').is_hidden()
    status('available','1.2.3',local=True)
    assert page.locator('#updateStatus').inner_text()=='本地开发版 1.2.3'
    assert page.locator('#localChannel').is_visible()
    page.screenshot(path=out/'settings-local-update.png')
    status('current')
    page.evaluate("recv({event:'compact',value:true})")
    page.set_viewport_size({'width':133,'height':37})
    assert page.locator('#bubble button').count()==3 and not page.locator('#bubbleUpdate').count()
    status('available','0.5.1')
    w=page.evaluate("messages.filter(m=>m.action==='bubbleSize').at(-1).width")
    assert 155<=w<=178,w
    page.set_viewport_size({'width':w,'height':37})
    assert page.evaluate("""[...document.querySelectorAll('#bubble button,#drag')].every(el=>{
        const r=el.getBoundingClientRect()
        return r.x>=0&&r.right<=innerWidth&&r.top>=0&&r.bottom<=innerHeight&&r.height>=25&&r.width>=15&&
          el.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2))
    })""")
    page.mouse.move(0,0)
    page.screenshot(path=out/'bubble-update.png')
    button=page.locator('#bubbleUpdate')
    assert button.is_enabled() and button.inner_text()=='' and button.get_attribute('aria-label')=='更新到 0.5.1 并重启'
    button.hover()
    page.wait_for_timeout(520)
    assert page.evaluate("messages.at(-1).label")=='更新到 0.5.1 并重启'
    button.click()
    assert page.evaluate("messages.at(-1)")==dict(action='installUpdate')
    assert not page.locator('dialog[open]').count()
    status('fetching','0.5.1',67)
    assert button.is_disabled()
    page.screenshot(path=out/'bubble-downloading.png')
    status('failed','0.5.1',error='校验失败')
    assert button.is_enabled() and '重试' in button.get_attribute('aria-label')
    button.click()
    assert page.evaluate("messages.filter(m=>m.action==='installUpdate').length")==2
    status('available','1.2.3',local=True)
    assert button.count()==1 and button.get_attribute('aria-label')=='更新到本地开发版 1.2.3 并重启'
    button.click()
    assert page.evaluate("messages.at(-1)")==dict(action='installUpdate')
    status('current')
    assert page.evaluate("messages.filter(m=>m.action==='bubbleSize').at(-1).width")==133
    assert page.locator('#bubble button').count()==3
    assert not page.evaluate("messages.some(m=>['capture','test','historyClean','historyDelete'].includes(m.action))")
    page.close()

def gate_settings(page):
    page.add_init_script("""
    // Observe the real module and its memory without replacing any export.
    window.kernels=[];
    WebAssembly.Instance=new Proxy(WebAssembly.Instance,{construct(target,args){
      const instance=Reflect.construct(target,args);
      if(instance.exports.gate_abi)kernels.push(instance.exports);
      return instance;
    }});
    window.kernelState=async()=>Array.from(new Uint8Array(
      await crypto.subtle.digest('SHA-256',kernels[0].memory.buffer)));
    window.messages=[];window.chrome||={};
    window.chrome.webview={
      addEventListener:(_,fn)=>{window.recv=data=>fn({data})},
      postMessage:j=>{messages.push(structuredClone(j));if(j.action==='ready')recv({
        event:'init',settings:{},devices:[{id:'test',name:'测试麦克风'},{id:'speaker',name:'USB Device'}],mode:'home'
      })}
    }""")
    page.goto(url)
    assert page.evaluate("kernels.length===1 && kernels[0].gate_abi()===2 && typeof kernels[0].send==='function'")
    def switch_edge(key):
        box=page.locator('input[data-key='+key+']').bounding_box()
        assert box and box['height']>0
        return box['x']+box['width']
    edge=switch_edge('mic')
    assert edge==switch_edge('system')
    def writes():
        return page.evaluate("messages.filter(m=>m.action==='save').map(m=>m.settings)")
    def fits():
        assert page.evaluate("""document.documentElement.scrollWidth<=innerWidth &&
            document.documentElement.scrollHeight<=innerHeight""")
    fits()
    page.locator('#settingsBtn').click()
    page.locator('#device').click()
    page.locator('[popover]:popover-open input').first.fill('USB')
    page.get_by_role('option',name='USB Device').click()
    assert writes()[-1]['device']=='speaker'
    page.locator('#device').click()
    page.keyboard.press('Escape')
    assert page.locator('#audioTab').is_visible()
    writes_before=writes()
    field=page.locator('#gain input')
    field.focus()
    field.fill('26')
    page.keyboard.press('Escape')
    assert field.input_value()=='10' and page.locator('#audioTab').is_visible()
    track=page.locator('#gain [role=slider]').bounding_box()
    page.mouse.move(track['x']+track['width']*.8,track['y']+track['height']/2)
    page.mouse.down()
    assert int(field.input_value())>=23
    page.keyboard.press('Escape')
    page.mouse.up()
    assert field.input_value()=='10' and page.locator('#audioTab').is_visible()
    assert writes_before==writes()
    page.locator('#gain [role=slider]').press('ArrowRight')
    assert writes()[-1]['gain']==11
    assert edge==switch_edge('enhance')
    page.locator('label[for=enhance]').click()
    assert writes()[-1]['enhance']==False
    volume=page.locator('#systemVolume [role=slider]')
    track=volume.bounding_box()
    y=track['y']+track['height']/2
    before=writes()
    idle=page.evaluate('kernelState()')
    page.mouse.move(track['x']+track['width']*.36,y)
    page.mouse.down()
    page.mouse.move(track['x']+track['width']*.8,y,steps=4)
    preview=int(volume.get_attribute('aria-valuenow'))
    assert 78<=preview<=82 and writes()==before
    dragging=page.evaluate('kernelState()')
    assert dragging!=idle
    page.mouse.up()
    assert page.evaluate('kernelState()')!=dragging
    assert writes()==before+[dict(before[-1],systemVolume=preview)]
    volume.press('End')
    assert writes()[-1]['systemVolume']==100
    fits()
    page.get_by_role('radio',name='录制',exact=True).click()
    page.locator('#maxEdge').click()
    page.get_by_role('option',name='原始尺寸优先').click()
    assert writes()[-1]['maxEdge']==0
    page.locator('label[for=follow]').click()
    assert writes()[-1]['follow']==False
    assert edge==switch_edge('follow')==switch_edge('cursor')
    page.screenshot(path=out/'record-prefs.png')
    page.locator('label[for=cursor]').click()
    assert writes()[-1]['cursor']==False
    page.locator('#days').click()
    page.get_by_role('option',name='30 天后',exact=True).click()
    assert page.evaluate("messages.at(-1)")==dict(action='days',days=30)
    page.evaluate("recv({event:'days',value:30})")
    assert page.locator('#days').inner_text()=='30 天后'
    fits()
    page.get_by_role('radio',name='快捷键').click()
    page.locator('#idleKeys [aria-pressed]').first.click()
    page.keyboard.press('Escape')
    assert page.evaluate('messages.at(-1)')==dict(action='listenKeys',value=False)
    assert page.locator('#keyTab').is_visible()
    fits()
    page.keyboard.press('Escape')
    assert page.locator('#home').is_visible()
    assert page.locator('#micInfo').inner_text()=='+11 dB'
    page.get_by_role('radio',name='高清').click()
    assert writes()[-1]['quality']==2
    fits()
    page.set_viewport_size(dict(width=350,height=410))
    fits()
    page.close()

def history(page, touch=False):
    page.add_init_script("""
    window.messages=[];
    window.chrome ||= {};
    window.chrome.webview={addEventListener:(_,f)=>{window.recv=data=>f({data})},
      postMessage:j=>{messages.push(j);
        if(j.action==='ready')recv({event:'init',settings:{},devices:[],mode:'home'})}}
    """)
    page.goto(url)
    page.set_default_timeout(3000)
    saved=dict(name='CueFrame-20261213-033419-0a9bf76b.mp4',video=True,pinned=True,bytes=313824,revision='old')
    def show(items,changed='',cleanup=None):
        page.evaluate("payload=>recv(payload)",dict(event='history',items=items,changed=changed,cleanup=cleanup))
    show([saved],cleanup=dict(count=0,protected=1,bytes=0))
    clear=page.locator('#clearHistory')
    assert clear.is_disabled()
    assert clear.inner_text()=='' and clear.get_attribute('aria-label')=='清理未固定'
    assert clear.locator('svg use').get_attribute('href')=='#cf-clean'
    assert page.evaluate("""[...document.querySelectorAll('.history-head>*')].every(el=>{
        const r=el.getBoundingClientRect()
        return r.left>=0&&r.right<=innerWidth&&el.scrollWidth<=el.clientWidth+1})""")
    row=page.locator('.history-entry').first
    pin=row.locator('.history-pin')
    tools=row.locator('.history-tools')
    remove=row.locator('.history-remove')
    opened=row.locator('.history-open')
    opacity=lambda: tools.evaluate("el=>Number(getComputedStyle(el).opacity)")
    if touch:
        assert opacity()==1
        pin.tap()
        assert page.evaluate('messages.at(-1).action')=='historyPin'
        page.close()
        return
    assert opacity()==0
    start=row.bounding_box()
    text=opened.locator('span').bounding_box()
    page.screenshot(path=out/'history-idle.png')
    row.hover()
    assert opacity()==1 and start==row.bounding_box() and text==opened.locator('span').bounding_box()
    assert pin.get_attribute('aria-label')=='取消固定'
    page.screenshot(path=out/'history-hover.png')
    def check_tip(button,label,detail=''):
        tip=page.get_by_role('tooltip')
        tip.wait_for(state='visible')
        assert tip.count()==1 and label in tip.inner_text() and detail in tip.inner_text()
        assert tip.get_attribute('id') in button.get_attribute('aria-describedby').split()
        assert tip.evaluate("""el=>{
            const reference=document.createElement('span');
            reference.style.backgroundColor='var(--tooltip-bg)';
            document.body.append(reference);
            const expected=getComputedStyle(reference).backgroundColor;
            reference.remove();
            return expected!=='rgba(0, 0, 0, 0)' && getComputedStyle(el).backgroundColor===expected;
        }""")
        assert button.evaluate("""b=>{
            const r=b.getBoundingClientRect(),t=document.querySelector('[role=tooltip]').getBoundingClientRect()
            return t.left>=0 && t.right<=innerWidth && t.top>=0 && t.bottom<=innerHeight &&
                (t.bottom<=r.top || t.top>=r.bottom)
        }""")
    pin.hover()
    check_tip(pin,'取消固定','取消后保留 7 天')
    page.wait_for_timeout(160)
    page.screenshot(path=out/'history-pin-tip.png')
    page.keyboard.press('Escape')
    assert page.locator('#history').is_visible() and not page.get_by_role('tooltip').count()
    assert not pin.get_attribute('aria-describedby')
    pin.click()
    assert page.evaluate('messages.at(-1)')==dict(action='historyPin',name=saved['name'],revision='old',value=False)
    updated=dict(saved,pinned=False,revision='updated',expires=1800000000)
    show([updated],updated['name'])
    assert pin.get_attribute('aria-pressed')=='false'
    assert pin.get_attribute('aria-label')=='固定保存' and '到期' in row.inner_text()
    page.mouse.move(10,200)
    assert opacity()==0
    opened.focus()
    page.keyboard.press('Tab')
    assert opacity()==1 and pin.evaluate('el=>el===document.activeElement')
    check_tip(pin,'固定保存','固定后不会自动清理')
    page.keyboard.press('Enter')
    assert page.evaluate('messages.at(-1).value')==True
    show([saved],saved['name'])
    remove.click()
    assert page.locator('#deleteDialog').is_visible()
    assert page.get_by_role('button',name='取消',exact=True).evaluate('el=>el===document.activeElement')
    page.screenshot(path=out/'history-delete.png')
    page.evaluate("recv({event:'shortcut',video:true})")
    page.keyboard.press('Escape')
    assert page.locator('#history').is_visible() and not page.locator('#deleteDialog').is_visible()
    assert not page.evaluate("messages.some(m=>['historyDelete','open','capture'].includes(m.action))")
    remove.click()
    page.get_by_role('button',name='永久删除',exact=True).click()
    assert page.evaluate("messages.filter(m=>m.action==='historyDelete')")==[dict(action='historyDelete',name=saved['name'],revision='old')]
    show([],saved['name'])
    assert '还没有素材' in page.locator('#recent').inner_text()
    assert clear.is_disabled()
    many=[dict(saved,name=f'CueFrame-20261213-0334{i:02d}-0a9bf76b.mp4',pinned=i<2,
               expires=1800000000,revision=str(i)) for i in range(37)]
    cleanup=dict(count=35,bytes=1073741824,protected=2,token='test-preview')
    show(many,cleanup=cleanup)
    assert clear.is_enabled() and page.locator('#count').inner_text()=='37'
    assert page.locator('.history-entry').count()==30
    clear.hover()
    check_tip(clear,'清理未固定','35 项 · 1.0 GB')
    page.wait_for_timeout(160)
    page.screenshot(path=out/'history-cleanup-tip.png')
    page.mouse.wheel(0,120)
    page.get_by_role('tooltip').wait_for(state='hidden')
    page.evaluate('scrollTo(0,0)')
    clear.click()
    prompt=page.locator('#cleanupDialog')
    assert prompt.is_visible() and '35 项' in prompt.inner_text() and '1.0 GB' in prompt.inner_text()
    assert '保留 2 项' in prompt.inner_text()
    assert prompt.get_by_role('button',name='取消').evaluate('b=>b===document.activeElement')
    page.keyboard.press('Escape')
    assert not page.evaluate("messages.some(m=>m.action==='historyClean')")
    page.locator('#moreHistory').click()
    assert page.locator('.history-entry').count()==37 and page.locator('#moreHistory').is_hidden()
    page.evaluate('window.scrollTo(0,0)')
    clear.click()
    prompt.get_by_role('button',name='永久删除').click()
    assert page.evaluate("messages.filter(m=>m.action==='historyClean')")==[dict(action='historyClean',token='test-preview')]
    show(many[:2],'*',dict(count=0,bytes=0,protected=2))
    assert clear.is_disabled() and page.locator('.history-entry').count()==2
    show(many,cleanup=cleanup)
    page.evaluate("window.scrollTo(0,620)")
    target=page.locator('.history-entry').nth(13)
    target.hover()
    assert target.locator('.history-tools').evaluate('e=>getComputedStyle(e).pointerEvents')=='auto'
    target.locator('.history-pin').click()
    offset=page.evaluate('scrollY')
    show(many,many[13]['name'])
    assert page.evaluate('scrollY')==offset and offset>0
    target.locator('.history-open').click()
    assert page.evaluate('messages.at(-1)')==dict(action='open',name=many[13]['name'])
    for video,label in [(True,'复制 MP4'),(False,'复制 PNG')]:
        info=dict(saved,event='preview',draft=False,video=video,url='data:,' if video else 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAE/wH+HVw1AAAAAElFTkSuQmCC')
        page.evaluate('info=>recv(info)',info)
        assert page.locator('#copyBtn').is_hidden()
        page.get_by_role('button',name=label,exact=True).click()
        assert page.evaluate('messages.at(-1).action')=='copy'
        assert page.locator('dialog[open]').count()==0
    page.evaluate("recv({event:'copied'})")
    assert page.locator('#home').is_visible() and page.locator('#preview').is_hidden()
    assert not page.locator('dialog[open]').count()
    page.close()

with sync_playwright() as pw:
    b=pw.chromium.launch(channel='chrome',headless=True)
    errors=[]
    p=b.new_page(viewport={'width':414,'height':452})
    p.on('pageerror',lambda exc:errors.append(str(exc)))
    native(p)
    offer=b.new_page(viewport={'width':414,'height':452})
    offer.on('pageerror',lambda exc:errors.append(str(exc)))
    updates(offer)
    fields=b.new_page(viewport={'width':414,'height':452})
    fields.set_default_timeout(3000)
    fields.on('pageerror',lambda exc:errors.append(str(exc)))
    gate_settings(fields)
    for width,touch in [(330,True),(414,False)]:
        h=b.new_page(viewport={'width':width,'height':452},has_touch=touch)
        h.on('pageerror',lambda exc:errors.append(str(exc)))
        history(h,touch)
    b.close()
    if errors: raise AssertionError(errors)
    print("web UI assertions passed")
