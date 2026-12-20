"""Exercise the packaged web frontend with synthetic desktop and MCP bridges."""
from pathlib import Path
import io
from PIL import Image
from playwright.sync_api import sync_playwright
base=Path(__file__).resolve().parents[1]
plugin=base/'plugin'
out=base/'build'/'ui'
out.mkdir(parents=True,exist_ok=True)
url=(plugin/'ui'/'Index.html').as_uri()
def mount(page,surface):
    page.set_default_timeout(3500)
    page.add_init_script("""
    window.messages=[];
    let selectionReplies=0;
    window.chrome ||= {};
    window.chrome.webview={addEventListener:(_,f)=>{window.recv=data=>f({data})},
        postMessage:j=>{messages.push(structuredClone(j));
        if(j.action==='selectionChoice')document.documentElement.dataset.selectionReplies=String(++selectionReplies);
        if(j.action==='ready')window.recv({event:'init',surface:'"""+surface+"""',settings:{},
            devices:[{name:'测试麦克风',id:'demo'}],mode:'home',version:'0.6.0'});}};
    """)
    page.goto(url)
    assert page.evaluate('messages[0].action')=='ready'
    assert page.locator('#home').is_hidden() and not page.locator('#expandBtn').count()
    assert not page.locator('#compactBtn,#exitBtn').count()

def recovery(page):
    mount(page,'history')
    page.evaluate("recv({event:'showTool',resume:true})")
    assert not page.evaluate("messages.some(x=>x.action==='history')")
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
    page.close()

def native(page):
    mount(page,'settings')
    page.evaluate("recv({event:'showTool'})")
    assert page.locator('#titlebar h1').inner_text()=='CueFrame 设置'
    assert page.locator('#titlebar button:visible').count()==1 and page.locator('#minBtn').is_visible()
    assert page.locator('#backBtn').is_hidden() and page.locator('#bubble').is_hidden()
    page.screenshot(path=out/'prefs.png')
    page.get_by_role('treeitem',name='录制').click()
    page.get_by_role('radio',name='60',exact=True).click()
    page.get_by_role('treeitem',name='声音').click()
    page.locator('input[data-key=system]').check()
    cfg=page.evaluate("messages.at(-1)")
    assert cfg['action']=='save' and cfg['settings']['fps']==60 and cfg['settings']['system']
    page.locator('#checkMic').click()
    page.evaluate("recv({event:'level',duration:1,input:0.01,out:0.2})")
    assert page.locator('#checkMic').inner_text().startswith('结束')
    page.locator('#checkMic').click()
    assert page.evaluate('messages.at(-1).action')=='finishTest'
    page.evaluate("recv({event:'audition',duration:1.02,heard:true,max:0.01,peak:0.2,suggest:17})")
    assert page.locator('#rawPlay').is_visible() and page.locator('#processedPlay').is_visible()
    page.screenshot(path=out/'audition.png',full_page=True)
    page.locator('#applyGain').click()
    assert page.evaluate('messages.at(-2).settings.gain')==17
    page.locator('#dismissTest').click()
    page.locator('#checkMic').click()
    page.locator('#minBtn').click()
    assert page.evaluate('messages.at(-1).action')=='minimize'
    page.evaluate("""recv({event:'hideTool'});
        recv({event:'audition',duration:.42,heard:true,max:.01,peak:.2,suggest:17});
        recv({event:'showTool',tab:''})""")
    assert page.locator('#comparison').is_visible() and '0.4' in page.locator('#diagnosis').inner_text()
    assert page.locator('#prefTabs [aria-label="快捷键"]').count()==1
    page.get_by_role('treeitem',name='快捷键').click()
    assert page.locator('#idleKeys .key-row').count()==3 and page.locator('#activeKeys .key-row').count()==4
    field=page.locator('#idleKeys .key-row').last
    assert field.get_by_role('group',name='识别视频链接').is_visible()
    assert page.locator('#activeKeys [aria-pressed]').first.get_attribute('data-focus')=='field/shortcut2'
    page.evaluate("recv({event:'bindings',keys:[{},{},{},{},{},{},{mods:2,vk:113,label:'Ctrl+F2'}]})")
    assert field.locator('kbd').all_text_contents()==['Ctrl','F2']
    field.locator('[aria-pressed]').click()
    page.keyboard.press('Control+Alt+L')
    assert page.evaluate('messages.at(-1)')==dict(action='updateKey',slot=6,mods=3,vk=76)
    page.evaluate("recv({event:'bindings',keys:[{},{},{},{},{},{},{mods:3,vk:76,label:'Ctrl+Alt+L'}],conflicts:[6]})")
    assert field.get_by_text('已占用',exact=True).is_visible()
    field.get_by_role('button',name='清除快捷键').click()
    assert page.evaluate('messages.at(-1)')==dict(action='updateKey',slot=6,mods=0,vk=0)
    page.evaluate("recv({event:'bindings',keys:[{},{},{},{},{},{},{vk:0,label:''}]})")
    assert field.get_by_text('已占用',exact=True).is_hidden() and not field.locator('kbd').count()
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
    page.get_by_role('treeitem',name='声音').click()
    assert page.locator('#permission').is_hidden() and page.locator('#notice').is_hidden()
    page.evaluate("recv({event:'showTool',tab:'audioTab',message:'请连接麦克风并刷新'})")
    assert page.locator('#notice').is_visible() and page.locator('#audioTab').is_visible()
    page.evaluate("recv({event:'devices',devices:[{id:'mic',name:'麦克风'}]})")
    assert page.locator('#notice').is_hidden()
    page.locator('#dismissTest').click()
    page.get_by_role('treeitem',name='快捷键').click()
    page.evaluate("""recv({event:'bindings',keys:[{vk:134,label:'Ctrl+Shift+Alt+F23'},
        {vk:135,label:'Ctrl+Shift+Alt+F24'},{},{},{},{},{vk:113,label:'Ctrl+F2'}]})""")
    for w in (330,350,381,414,500,670):
        page.set_viewport_size({'width':w,'height':452})
        kind='radio' if w<500 else 'treeitem'
        page.get_by_role(kind,name='快捷键').wait_for()
        assert page.locator('#prefTabs [aria-label="快捷键"]').count()==1
        assert page.locator('#keyTab').is_visible()
        assert page.evaluate("""document.documentElement.scrollWidth<=innerWidth &&
            [...document.querySelectorAll('#keyTab button')].every(e=>{
              const r=e.getBoundingClientRect();
              return r.x>=0 && r.right<=innerWidth && r.bottom<=innerHeight;
            })""")
        page.screenshot(path=out/f'long{w}.png')
    page.get_by_role('treeitem',name='存储').click()
    page.locator('#openLibrary').click()
    assert page.evaluate('messages.at(-1).action')=='openHistory'
    page.evaluate("recv({event:'toast',text:'合成提示'});recv({event:'hideTool'})")
    assert page.locator('#toast').is_hidden()
    page.close()
    return cfg['settings']

def bubble(page,settings,dpi):
    mount(page,'bubble')
    assert page.locator('#bubble').is_visible() and page.locator('#studio').is_hidden()
    assert page.locator('#bubble button').evaluate_all("bs=>bs.map(b=>b.getAttribute('aria-label'))")==[
        '截图标注','录屏讲解','识别视频链接','参考画板','设置']
    assert page.evaluate("""new Set([...document.querySelectorAll('#bubble button')].map(el=>
        getComputedStyle(el).color)).size===1""")
    page.evaluate("recv({event:'toast',text:'收起后提示'})")
    assert page.locator('#toast').is_hidden()
    shot=page.screenshot(path=out/f'bubble-{dpi}.png',omit_background=True)
    # All four corners are genuinely transparent. The border must continue
    # across the top/bottom/left/right centres with an antialiased transition.
    alpha=Image.open(io.BytesIO(shot)).getchannel('A')
    w,h=alpha.size
    for x,y in [(0,0),(w-1,0),(0,h-1),(w-1,h-1)]:
        assert alpha.getpixel((x,y))==0
        corner=alpha.crop((min(x,w-12),min(y,h-12),min(x,w-12)+12,min(y,h-12)+12))
        assert any(corner.histogram()[1:-1])
    for x,y in [(w//2,0),(w//2,h-1),(0,h//2),(w-1,h//2)]:
        assert alpha.getpixel((x,y))>0,(dpi,x,y)
    assert page.evaluate("""[...document.querySelectorAll('#bubble button,#drag')].every(el=>{
        const r=el.getBoundingClientRect()
        return r.x>=0&&r.right<=innerWidth&&r.top>=0&&r.bottom<=innerHeight&&r.height>=25&&r.width>=15&&
          el.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2))
    })""")
    if dpi!=1:
        page.close()
        return
    page.mouse.move(-20,-20)
    page.wait_for_timeout(3250)
    assert page.locator('#bubble').evaluate("b=>Number(getComputedStyle(b).opacity)") == .78
    page.locator('#bubble [data-act=video]').hover()
    assert page.locator('#bubble').evaluate("b=>Number(getComputedStyle(b).opacity)") == 1
    page.wait_for_timeout(150)
    assert not page.evaluate("messages.some(m=>m.action==='bubbleTip'&&m.label)")
    page.wait_for_timeout(400)
    hint=page.evaluate('messages.at(-1)')
    assert hint['action']=='bubbleTip' and hint['label']=='录屏讲解' and 0<hint['anchor']<.5
    assert not page.locator('[role=tooltip]:visible').count()
    page.keyboard.press('Escape')
    assert page.evaluate('messages.at(-1)')=={'action':'bubbleTip'}
    recognize=page.locator('#bubbleRecognize')
    page.evaluate("recv({event:'bindings',keys:[{},{},{},{},{},{},{mods:2,vk:113,label:'Ctrl+F2'}]})")
    assert recognize.get_attribute('aria-keyshortcuts')=='Control+F2'
    recognize.hover()
    page.wait_for_timeout(500)
    assert page.evaluate('messages.at(-1).label')=='识别视频链接 · Ctrl+F2'
    recognize.click()
    assert page.evaluate("messages.at(-1)")==dict(action='recognize')
    old=recognize.bounding_box()
    page.evaluate("recv({event:'recognizing',value:true})")
    page.mouse.move(-20,-20)
    assert recognize.get_attribute('aria-label')=='取消识别' and recognize.get_attribute('aria-busy')=='true'
    assert page.locator('#bubble').evaluate("b=>!b.getAnimations().some(a=>a.animationName==='cue-idle')")
    assert recognize.bounding_box()==old and not page.evaluate("messages.some(m=>m.action==='bubbleSize')")
    page.screenshot(path=out/'bubble-recognizing.png',omit_background=True)
    recognize.click()
    assert page.evaluate("messages.filter(m=>m.action==='recognize').length")==2
    page.evaluate("recv({event:'recognizing',value:false});recv({event:'bindings',keys:[{},{},{},{},{},{},{label:'Alt+F3'}],conflicts:[6]})")
    assert recognize.get_attribute('aria-label')=='识别视频链接' and not recognize.get_attribute('aria-keyshortcuts')
    page.mouse.move(-20,-20)
    recognize.hover()
    page.wait_for_timeout(500)
    assert page.evaluate('messages.at(-1).label')=='识别视频链接 · Alt+F3 已占用'
    page.evaluate("recv({event:'bindings',keys:[{},{},{},{},{},{},{label:''}]})")
    assert recognize.get_attribute('data-shortcut')=='' and not recognize.get_attribute('aria-keyshortcuts')
    page.locator('#bubbleSettings').click()
    assert page.evaluate('messages.at(-1).action')=='openSettings'
    page.locator('#bubbleBoard').click()
    assert page.evaluate('messages.at(-1)')==dict(action='board',op='show',name='')
    page.locator('#bubbleBoard').click(button='right')
    assert page.evaluate('messages.at(-1).action')=='bubbleMenu'
    assert page.locator('#bubble').is_visible() and page.locator('#studio').is_hidden()
    page.evaluate("cfg=>recv({event:'preferences',settings:cfg,days:7})",settings)
    page.locator('#bubble [data-act=shot]').click()
    assert page.evaluate("messages.at(-1).action==='capture'&&!messages.at(-1).video")
    page.locator('#bubble [data-act=video]').click()
    assert page.evaluate("messages.at(-1)")==dict(action='capture',video=True,settings=settings)
    before=page.locator('#drag').bounding_box()
    page.evaluate("recv({event:'copied'})")
    assert page.locator('#drag svg').is_visible() and page.locator('#drag').bounding_box()==before
    page.mouse.move(0,0)
    page.screenshot(path=out/'bubble-copied.png',omit_background=True)
    page.locator('#drag svg').wait_for(state='detached')
    page.evaluate("recv({event:'shortcut',video:true})")
    assert page.evaluate("messages.at(-1).action==='capture'&&messages.at(-1).video")
    page.evaluate("recv({event:'devices',devices:[]})")
    page.locator('#bubble [data-act=video]').click()
    event=page.evaluate("messages.at(-1)")
    assert event['action']=='openSettings' and event['tab']=='audioTab' and '麦克风' in event['message']
    # The assistant's one-shot mute must not change subsequent local recordings.
    page.evaluate("""cfg=>recv({event:'init',surface:'bubble',mode:'video',link:'once',
        settings:{...cfg,mic:true},devices:[{id:'test',name:'test'}],launchSettings:{...cfg,mic:false}})""",settings)
    assert page.evaluate("messages.at(-1).action==='capture'&&!messages.at(-1).settings.mic&&messages.at(-1).launch==='once'")
    page.locator('#bubble [data-act=video]').click()
    assert page.evaluate("messages.at(-1).action==='capture'&&messages.at(-1).settings.mic&&!messages.at(-1).launch")
    assert not page.evaluate("messages.some(m=>m.action==='compact')")
    assert page.locator('#bubble').is_visible() and page.locator('#studio').is_hidden()
    page.close()

def updates(page,strip):
    mount(page,'settings')
    def status(phase,version='',percent=0,error='',local=False):
        page.evaluate("event=>recv(event)",dict(event='update',phase=phase,available=version,
                                                automatic=True,progress=percent,error=error,local=local,development=local))
    status('idle')
    page.get_by_role('treeitem',name='更新',exact=True).click()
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
    page.locator('#releaseNotes').click()
    assert page.evaluate("messages.at(-1)")==dict(action='releaseNotes')
    status('current')
    page.close()
    page=strip
    mount(page,'bubble')
    assert page.locator('#bubble button').count()==5 and not page.locator('#bubbleUpdate').count()
    status('available','0.5.1')
    w=page.evaluate("messages.filter(m=>m.action==='bubbleSize').at(-1).width")
    assert w==231,w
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
    assert page.evaluate("messages.filter(m=>m.action==='bubbleSize').at(-1).width")==198
    assert page.locator('#bubble button').count()==5
    assert not page.evaluate("messages.some(m=>['capture','test','historyClean','historyDelete'].includes(m.action))")
    page.close()

def settings_headings(page):
    mount(page,'settings')
    for width in (670,330):
        page.set_viewport_size(dict(width=width,height=482))
        headers,edges=[],[]
        for tab,count in [('录制',2),('快捷键',2),('存储',1),('更新',1),('声音',2)]:
            page.get_by_role('radio' if width<500 else 'treeitem',name=tab,exact=True).click()
            pane=page.locator('#prefs .pane:visible')
            assert pane.get_by_role('heading',level=2).count()==count
            rows=pane.locator('.properties > header').evaluate_all("""bars=>bars.map(bar=>{
                const title=bar.querySelector('h2'),icon=bar.querySelector(':scope>svg');
                const style=getComputedStyle(title);
                if(bar.children.length!==2 || title.children.length)throw Error('Interactive group heading: '+title.textContent);
                const r=bar.getBoundingClientRect(),g=icon.getBoundingClientRect();
                return [r.height,g.x-r.x,g.width,g.height,title.getBoundingClientRect().x-r.x,
                        style.fontSize,style.fontWeight,style.lineHeight,style.color]
            })""")
            assert len(rows)==count and all(row[2]==row[3]>0 for row in rows)
            headers.extend(rows)
            edges.extend(pane.get_by_role('switch').evaluate_all("els=>els.map(e=>e.getBoundingClientRect().right)"))
        assert all(row==headers[0] for row in headers),headers
        assert len(edges)==6 and max(edges)-min(edges)<1,edges
        for key,name in [('mic','麦克风'),('system','系统声音')]:
            title=pane.get_by_role('heading',name=name,exact=True)
            control=pane.get_by_role('switch',name='启用'+name,exact=True)
            assert pane.locator(f'header + #{key}Row #{key}').is_visible()
            before=control.is_checked()
            title.click()
            assert control.is_checked()==before
            label=pane.locator(f'label[for={key}]')
            label.click()
            assert control.is_checked()!=before
            assert pane.locator('#checkMic').is_disabled()==(key=='mic')
            label.click()
            assert control.is_checked()==before
        assert pane.locator('#testRow #checkMic').is_enabled()
        assert pane.evaluate('e=>e.scrollWidth<=e.clientWidth && e.scrollHeight<=e.clientHeight')
    page.locator('#checkMic').click()
    assert page.locator('#testing').is_visible()
    page.locator('#micRow label').click()
    assert page.evaluate("messages.slice(-2).map(m=>m.action)")==['cancelTest','save']
    assert page.locator('#testing').is_hidden() and page.locator('#checkMic').is_disabled()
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
        event:'init',surface:'settings',settings:{},devices:[{id:'test',name:'测试麦克风'},{id:'speaker',name:'USB Device'}],mode:'home'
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
    page.get_by_role('treeitem',name='录制',exact=True).click()
    page.locator('#maxEdge').click()
    page.get_by_role('option',name='原始尺寸优先').click()
    assert writes()[-1]['maxEdge']==0
    page.locator('label[for=follow]').click()
    assert writes()[-1]['follow']==False
    assert edge==switch_edge('follow')==switch_edge('cursor')
    page.screenshot(path=out/'record-prefs.png')
    page.locator('label[for=cursor]').click()
    assert writes()[-1]['cursor']==False
    page.get_by_role('treeitem',name='存储').click()
    page.locator('#days').click()
    page.get_by_role('option',name='30 天后',exact=True).click()
    assert page.evaluate("messages.at(-1)")==dict(action='days',days=30)
    page.evaluate("recv({event:'days',value:30})")
    assert page.locator('#days').inner_text()=='30 天后'
    fits()
    page.get_by_role('treeitem',name='快捷键').click()
    page.locator('#idleKeys [aria-pressed]').first.click()
    page.keyboard.press('Escape')
    assert page.evaluate('messages.at(-1)')==dict(action='listenKeys',value=False)
    assert page.locator('#keyTab').is_visible()
    fits()
    page.keyboard.press('Escape')
    assert page.evaluate('messages.at(-1).action')=='minimize'
    assert page.locator('#home').is_hidden()
    page.evaluate("recv({event:'showTool',tab:'videoTab'})")
    assert page.locator('#micInfo').inner_text()=='+11 dB'
    page.get_by_role('radio',name='高清').click()
    assert writes()[-1]['quality']==2
    fits()
    page.set_viewport_size(dict(width=350,height=410))
    fits()
    page.close()

def history(page, touch=False):
    mount(page,'history')
    page.evaluate("recv({event:'showTool'})")
    assert page.evaluate('messages.at(-1).action')=='history'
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
    before=page.evaluate('messages.length')
    page.evaluate("recv({event:'hideTool'});recv({event:'showTool',resume:true})")
    assert page.locator('#preview').is_visible() and page.evaluate('messages.length')==before
    page.locator('#backBtn').click()
    assert page.evaluate('messages.at(-1).action')=='history'
    show([saved])
    assert page.locator('#history').is_visible() and page.locator('#preview').is_hidden()
    assert page.locator('#backBtn').is_hidden() and not page.locator('dialog[open]').count()
    page.evaluate('info=>recv(info)',dict(info,draft=True))
    page.locator('#retry').click()
    page.locator('#decision').get_by_role('button',name='丢弃').click()
    assert page.evaluate('messages.at(-1).action')=='discard'
    page.evaluate("recv({event:'discarded'})")
    assert page.evaluate('messages.at(-1).action')=='capture'
    assert page.locator('#preview').is_hidden() and page.locator('#history').is_visible()
    page.close()

with sync_playwright() as pw:
    b=pw.chromium.launch(channel='chrome',headless=True)
    errors=[]
    def window(width=670,height=482,dpi=1):
        p=b.new_page(viewport={'width':width,'height':height},device_scale_factor=dpi)
        p.set_default_timeout(3500)
        p.on('pageerror',lambda exc:errors.append(str(exc)))
        return p
    recovery(window(460,510))
    settings=native(window())
    for dpi in (1,1.25,1.5,2):
        bubble(window(198,37,dpi),settings,dpi)
    updates(window(),window(198,37))
    settings_headings(window())
    gate_settings(window())
    for width,touch in [(330,True),(414,False)]:
        h=b.new_page(viewport={'width':width,'height':452},has_touch=touch)
        h.on('pageerror',lambda exc:errors.append(str(exc)))
        history(h,touch)
    b.close()
    if errors: raise AssertionError(errors)
    print("web UI assertions passed")
