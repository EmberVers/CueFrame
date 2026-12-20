"""Synthetic G.A.T.E desktop WebView events. No real clipboard, history, downloads or media devices."""
from pathlib import Path
from playwright.sync_api import sync_playwright
from PIL import Image, ImageDraw
import hashlib, json, io, math, re, subprocess, time

root = Path(__file__).resolve().parents[1]
ui = root / 'plugin' / 'ui'
out = root / 'build' / 'board-check'
out.mkdir(parents=True, exist_ok=True)
SCRIPTS = ['core', 'motion', 'canvas', 'controls', 'timeline', 'io', 'links', 'main']
URL = 'https://studio.cueframe.invalid/'
MEDIA = 'https://board.cueframe.invalid/'
FILES = {}


def register(binary, ext):
    key = hashlib.sha256(binary).hexdigest() + ext
    FILES[key] = binary
    return key


def media():
    # Deliberately different stills, a moving subject, and variable GIF delays.
    keys = []
    for i in range(3):
        image = Image.new('RGB', (400, 250), ['#162128','#242336','#31271e'][i])
        d = ImageDraw.Draw(image)
        for j in range(8):
            t = (j/7.-.5)*math.pi
            x = 194 + 117*math.sin(t+i*.45)
            y = 124 - 68*math.cos(t*1.6 + i*.5)
            r = 12 + 2*j
            d.ellipse((x-r,y-r,x+r,y+r), fill=['#56b6aa','#a18df5','#e48f58'][i],
                      outline='#efe9da',width=2)
        b = io.BytesIO()
        image.save(b,'PNG')
        keys.append(register(b.getvalue(),'.png'))
    frames = [Image.new('RGB',(192,112),('#ea6850','#5cb88c','#a2bbff','#ffcb79')[j]) for j in range(4)]
    buf = io.BytesIO()
    frames[0].save(buf,'GIF',save_all=True,append_images=frames[1:],duration=[400,100,200,300],loop=0)
    keys.append(register(buf.getvalue(),'.gif'))
    video = out/'motion.mp4'
    subprocess.run(['ffmpeg','-nostdin','-loglevel','error','-f','lavfi','-i','testsrc2=s=512x288:r=24:d=4',
                    '-c:v','libx264','-threads','2','-pix_fmt','yuv420p','-movflags','faststart','-y',str(video)],
                   check=True,creationflags=subprocess.CREATE_NO_WINDOW)
    keys.append(register(video.read_bytes(),'.mp4'))
    return keys


def http(route):
    url=route.request.url
    if url.startswith(URL):
        file=ui/url[len(URL):]
        if file.is_file() and file.parent==ui:
            return route.fulfill(path=file)
    if url.startswith(MEDIA):
        key=url[len(MEDIA):]
        if key in FILES:
            data=FILES[key]
            headers={'Access-Control-Allow-Origin':'*','Accept-Ranges':'bytes'}
            mime={'.png':'image/png','.mp4':'video/mp4','.gif':'image/gif'}[Path(key).suffix]
            m=re.fullmatch(r'bytes=(\d+)-(\d*)',route.request.headers.get('range',''))
            if m:
                start=int(m[1])
                end=int(m[2]) if m[2] else len(data)-1
                headers['Content-Range']=f'bytes {start}-{end}/{len(data)}'
                return route.fulfill(body=data[start:end+1],content_type=mime,status=206,headers=headers)
            return route.fulfill(body=data,content_type=mime,headers=headers)
    route.abort()


def wait(p, expression, timeout=5):
    end = time.monotonic() + timeout
    while not p.evaluate(expression):
        if time.monotonic() > end:
            raise AssertionError('Timed out waiting for ' + expression)
        p.wait_for_timeout(35)


def bootstrap(browser, dpi=1):
    p=browser.new_page(viewport={'width':1280,'height':800},device_scale_factor=dpi)
    p.set_default_timeout(4500)
    errors=[]
    p.on('pageerror',lambda e:errors.append(str(e)))
    p.route("**/*",http)
    keys=media()
    p.add_init_script("""
      window.assetKeys=""" + json.dumps(keys) + """;
      const listeners=[], events=[];
      window.historyMessages=events;
      window.recv=j=>{for(const cb of listeners)cb({data:j});};
      const webview=window.chrome.webview={
        addEventListener:(type,cb)=>{if(type==='message')listeners.push(cb)},
        postMessage:m=>{
          events.push(structuredClone(m));
          if(m.action==='ready') recv({event:'init',surface:'board',settings:{},devices:[],link:'',mode:'home'});
          if(m.action==='maximize')recv({event:'board',what:'maximize',value:window.zoomed=!window.zoomed});
          if(m.action!=='board')return;
          const done=value=>queueMicrotask(()=>recv({event:'board',what:'result',id:m.id,value}));
          if(m.op==='hide')recv({event:'board',what:'hide'});
          if(m.op==='screen')recv({event:'board',what:'screen',value:m.value});
          if(m.op==='restore')done({doc:{nodes:[]},tools:{video:true,links:true}});
          if(m.op==='index')done(m.key.endsWith('.gif')?{frames:4,fps:4,duration:1,times:[0,.4,.5,.7]}:{frames:96,fps:24,duration:4});
          if(m.op==='import')done({assets:assetKeys.map((key,i)=>({key,name:'测试素材'+i}))});
          if(m.op==='history')done({items:[]});
          if(m.op==='paste')done({cancelled:true});
          if(m.op==='image')done({assets:[{key:assetKeys[0],name:'剪贴板.png'}]});
          if(m.op==='relink')done({assets:[{key:assetKeys[1],name:'新文件.png'}]});
          if(m.op==='prepare')done({video:true,links:true});
          if(m.op==='save'){window.saved=m.doc;done({title:'节奏与姿态',saved:true})}
          if(m.op==='open')done({title:'节奏与姿态',saved:true,doc:window.saved});
          if(m.op==='reset')done({});
          if(m.op==='render')done({asset:{key:assetKeys[2]}});
          if(m.op==='copy')done({count:m.items.length});
          if(m.op==='probe')done({title:'已解析的公开链接',heights:[1080,720]});
          if(m.op==='download'){
            if(window.holdDownload)queueMicrotask(()=>recv({event:'board',what:'progress',id:m.id,value:{phase:'video',done:10240,total:102400,speed:2048,eta:45}}));
            else done({asset:{key:assetKeys[4]}});
          }
          if(m.op==='cancel')queueMicrotask(()=>recv({event:'board',what:'result',id:m.task,error:'已取消'}));
          if(m.op==='draft' && m.id)done({});
        }
      };
    """)
    p.goto(URL+'Index.html')
    p.evaluate('''() => {
      const boardCSS='''+json.dumps((root/'board'/'board.css').read_text('utf-8'))+';\n'+
      '\n'.join((root/'board'/f'{name}.js').read_text('utf-8') for name in SCRIPTS)+
      '\nwindow.test={state,players,metadata,get,select,fit,draw,seek,infoOf,playGroup,addAssets,addLinks,photo,makeNode,mark,extract,arrange,stepEdit,members,following,edit,firstOf,rangeOf,frameAt,updateVisibility,ui};}')
    p.evaluate('for (let i=0;i<2;++i) recv({event:"board",what:"show",intent:{}})')
    wait(p, 'test.state.initialized')
    assert p.evaluate("historyMessages.filter(m=>m.op==='restore').length===1")
    return p, errors


def shot(p,name):
    p.wait_for_timeout(150)
    p.screenshot(path=out/(name+'.png'))


def quick(p):
    shot(p,'empty')
    assert not p.get_by_role('button',name='返回 CueFrame').count()
    p.get_by_role('button',name='最大化画板').click()
    p.get_by_role('button',name='还原画板').click()
    assert p.evaluate("historyMessages.filter(m=>m.action==='maximize').length===2&&!window.zoomed")
    p.get_by_role('button',name='全屏',exact=True).click()
    assert p.locator('.cf-head').is_hidden()
    p.get_by_role('button',name='退出全屏').click()
    assert p.locator('.cf-head').is_visible()
    p.mouse.move(214,325)
    p.mouse.wheel(0,-100)
    wait(p,"test.ui.zoomLabel.textContent==='112.5%'")
    p.locator('.cf-zoom').click()
    p.get_by_role('button',name='原始像素').click()
    wait(p,"test.ui.zoomLabel.textContent==='100%'")
    p.keyboard.press('Control+i')
    wait(p, 'test.state.nodes.length===5 && test.metadata.size===2')
    wait(p, '[...test.players.values()].every(x=>x.ready||x.error)')
    assert p.evaluate("""[...test.players.values()].every(x=>!x.error&&x.play) &&
        [...document.querySelectorAll('.cf-object img')].length===3 &&
        [...document.querySelectorAll('.cf-object img')].every(img=>img.naturalWidth===400 && !img.closest('.cf-media').querySelector('.cf-asset-state').offsetWidth)""")
    p.wait_for_timeout(300)
    print('players',p.evaluate('[...test.players.values()].map(x=>[x.error,!!x.video,x.video?.videoWidth,x.canvas?.width,x.play])'))
    shot(p,'imported')
    p.keyboard.press('Space')
    p.keyboard.press('Escape')
    p.locator('.cf-media').last.click()
    p.keyboard.press('Home')
    p.locator('input[aria-label=帧号]').fill('24')
    p.keyboard.press('Enter')
    p.keyboard.press('[')
    p.locator('input[aria-label=帧号]').fill('65')
    p.keyboard.press('Enter')
    p.keyboard.press(']')
    shot(p,'timeline')
    p.set_viewport_size({'width':620,'height':480})
    shot(p,'compact')
    assert p.evaluate("""[...document.querySelectorAll('.cf-head button,.cf-time-row button')].filter(el=>el.offsetWidth).every(el=>{
        const r=el.getBoundingClientRect();return r.left>=0&&r.top>=0&&r.right<=innerWidth&&r.bottom<=innerHeight &&
            el.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2))})""")
    p.set_viewport_size({'width':1280,'height':800})
    assert p.evaluate('test.rangeOf(test.state.nodes[4])')==[24,65]
    p.keyboard.press('k')
    wait(p, 'test.state.nodes.length===6')
    assert p.evaluate('test.state.nodes[5].a===24&&test.state.nodes[5].b===65&&test.state.nodes[5].clip===true')
    p.keyboard.press('Control+c')
    assert p.evaluate('historyMessages.filter(m=>m.op==="copy").at(-1).items[0].mode')=='clip'
    p.keyboard.press('Control+z')
    assert p.evaluate('test.state.nodes.length')==5
    p.keyboard.press('Control+Shift+z')
    assert p.evaluate('test.state.nodes.length')==6
    shot(p,'clip')
    print('UI: import, play, range, extract, copy, undo and redo passed.')


def drag(p, left, right, button='left', modifiers=()):
    for key in modifiers:
        p.keyboard.down(key)
    p.mouse.move(*left)
    p.mouse.down(button=button)
    p.mouse.move(*right,steps=9)
    p.mouse.up(button=button)
    for key in reversed(modifiers):
        p.keyboard.up(key)
    p.wait_for_timeout(50)


def point(loc,x=.5,y=.5):
    r=loc.bounding_box()
    assert r is not None
    return r['x']+x*r['width'],r['y']+y*r['height']


def move(p,loc,dx,dy,modifiers=()):
    x,y=point(loc)
    drag(p,(x,y),(x+dx,y+dy),modifiers=modifiers)


def choose(p,label):
    p.get_by_role('menuitem',name=label,exact=True).click()


def submit(p,text,multi=False):
    edit=p.locator('dialog[open] textarea' if multi else 'dialog[open] input')
    edit.fill(text)
    edit.press('Control+Enter' if multi else 'Enter')
    wait(p,'!document.querySelector("dialog[open]")')
    p.wait_for_timeout(70)


def reset(p):
    p.keyboard.press('Control+k')
    if p.locator('dialog[open]').count():
        p.get_by_role('button',name='不保存').click()
    wait(p, 'test.state.nodes.length===0 && !test.state.loading')


def timeline_checks(p):
    kb=p.keyboard.press
    motion=p.locator('.cf-media').nth(4)
    motion.click()
    rail=p.locator('.cf-time-rail')
    wait(p,"test.ui.frameInput.value==='65'")
    selected="test.state.nodes[4]"
    get=lambda e:p.evaluate("(()=>{const n="+selected+";return "+e+"})()")
    rail.hover(position={'x':80,'y':10})
    wait(p,"!test.ui.peek.hidden && test.ui.peek.querySelector('video')?.readyState>=2")
    assert get('n.frame')==65 and get('test.rangeOf(n)')==[24,65]
    shot(p,'peek')
    p.mouse.move(100,200)
    assert p.locator('.cf-peek').is_hidden()
    drag(p,point(rail,.91),point(rail,.11))
    assert get('n.frame') in (11,12) and get('test.rangeOf(n)')==[24,65]
    track=p.locator('.cf-time-range')
    drag(p,point(track,.4),point(track,.49))
    a,b=get('test.rangeOf(n)')
    assert a>24 and b-a==41,(a,b)
    kb('Control+z')
    assert get('test.rangeOf(n)')==[24,65]
    wait(p,"test.ui.rangeText.textContent.startsWith('24 – 65')")
    drag(p,point(p.locator('.cf-in')),point(track,.51))
    assert get('n.in') in (49,50) and get('n.out')==65,get('test.rangeOf(n)')
    kb('End');kb('[')
    assert get('[n.in,n.out,test.rangeOf(n)]')==[96,96,None]
    kb('Alt+x')
    kb('Home');kb('Shift+ArrowRight');kb('.');kb(',')
    assert get('[n.in,n.out,n.frame]')==[0,0,11]
    move(p,motion,40,0,['Alt'])
    assert get('n.frame')==19,get('n.frame')
    kb(']')
    assert get('test.rangeOf(n)')==[1,19]
    kb('Control+c')
    assert p.evaluate('historyMessages.filter(m=>m.op==="copy").at(-1).items[0].mode')=='original'
    motion.click(button='right')
    choose(p,'仅复制时间轴选段')
    assert p.evaluate('historyMessages.filter(m=>m.op==="copy").at(-1).items[0].mode')=='clip'
    kb('Control+Shift+c')
    assert p.evaluate('historyMessages.filter(m=>m.op==="copy").at(-1).items[0].mode')=='frame'
    kb('Alt+x')
    kb('F11')
    wait(p,"test.state.screen && test.state.solo===test.state.nodes[4].id")
    kb('Tab')
    wait(p,"test.state.clean && !test.ui.timeline.offsetWidth")
    kb('Tab');kb('Escape')
    wait(p,"!test.state.screen && !test.state.solo")
    p.locator('.cf-media').nth(3).click()
    wait(p, "test.ui.frameTotal.textContent==='/ 4'")
    kb('Home');kb('ArrowRight')
    wait(p,"test.ui.time.textContent==='00:00.400'")
    rail.hover()
    wait(p,"!!test.ui.peek.querySelector('canvas')")
    assert p.evaluate('test.state.nodes[3].frame')==2
    p.mouse.move(80,120)
    motion.click(modifiers=['Shift'])
    kb('Shift+Space')
    wait(p,'[...test.players.values()].slice(0,2).every(x=>x.play&&x.visible)')
    p.wait_for_timeout(230)
    kb('Space')
    wait(p,'[...test.players.values()].every(x=>!x.play)')
    p.locator('.cf-rate [role=combobox]').click()
    p.get_by_role('option',name='0.5×',exact=True).click()
    wait(p,"test.state.nodes[3].speed===.5 && test.state.nodes[4].speed===.5")
    p.locator('.cf-time-row [aria-label=循环]').click()
    wait(p,"!test.state.nodes[3].loop && !test.state.nodes[4].loop")
    kb('Control+s')
    p.get_by_role('button',name='继续保存').click()
    wait(p,"!test.state.dirty && !!window.saved")
    assert p.evaluate('saved.nodes.length')==6
    kb('Control+o')
    wait(p,"test.state.ids.size===0 && test.state.nodes[3].speed===.5 && [...test.players.values()].every(x=>!x.play)")
    print('Timeline: hover, rail isolation, shift/resize/undo, cross, step, scrub, copy, F11, VFR, pause, speed, loop and restore passed.')


def canvas_checks(p):
    kb=p.keyboard.press
    reset(p)
    p.get_by_role('button',name='导入素材',exact=True).click()
    wait(p,'test.state.nodes.length===5 && !test.state.pending')
    kb('Space')
    kb('Escape')
    images=p.locator('.cf-media')
    a,b,c=[images.nth(i) for i in range(3)]
    a.click()
    b.click(modifiers=['Shift'])
    c.click(modifiers=['Control'])
    b.click(modifiers=['Control','Shift'])
    assert p.evaluate('test.state.ids.size')==2
    c.click(modifiers=['Shift'])
    assert p.evaluate('test.state.ids.size')==1
    kb('Control+Shift+i')
    assert p.evaluate('test.state.ids.size')==4
    kb('Escape')
    drag(p,(29,85),point(b,.6,.7))
    assert p.evaluate('test.state.ids.size')==2
    kb('Control+g')
    kb('Escape');a.click()
    assert p.evaluate('test.state.ids.size')==2
    kb('F2');submit(p,'参考组')
    assert p.evaluate('test.state.nodes.filter(n=>n.tag==="参考组").length')==2
    kb('Control+Shift+g')
    kb('Escape');a.click()
    assert p.evaluate('test.state.ids.size')==1
    kb('c')
    submit(p,'节奏 A')
    wait(p,"test.state.nodes.length===6 && test.state.nodes[5].type==='region'")
    r=p.locator('.cf-region-heading').first
    shot(p,'frame')
    pos=lambda:p.evaluate('test.state.nodes.map(n=>[n.x,n.y,n.w,n.h])')
    before=pos()
    move(p,r,35,42)
    after=pos()
    assert before[0][0]<after[0][0] and before[1:5]==after[1:5]
    assert abs((after[5][1]-before[5][1])-(after[0][1]-before[0][1]))<.02
    kb('Control+z');p.wait_for_timeout(50)
    before=pos()
    move(p,p.locator('.cf-region .cf-se').first,48,32)
    after=pos()
    assert before[:5]==after[:5] and after[5][2]>before[5][2] and after[5][3]>before[5][3]
    r.click(button='right')
    choose(p,'填充不透明度…')
    slider=p.locator('dialog[open] [role=slider]')
    slider.press('End')
    p.get_by_role('button',name='应用',exact=True).click()
    wait(p,'test.state.nodes[5].opacity===80')
    r.click(button='right')
    choose(p,'注释框颜色…')
    shot(p,'color')
    p.locator('.gate-color-swatches button').first.click()
    p.get_by_role('button',name='应用',exact=True).click()
    wait(p,'!document.querySelector("dialog[open]")')
    wait(p,"test.state.nodes[5].color.toLowerCase()==='#ff8636'")
    r.dblclick()
    submit(p,'节奏对照')
    assert p.evaluate('test.state.nodes[5].text')=='节奏对照'
    kb('Delete')
    assert p.evaluate('test.state.nodes.length===5')
    c.click()
    kb('Control+n')
    submit(p,'起势\n收势',True)
    n=p.locator('.cf-note')
    assert p.evaluate('test.state.nodes[5].owner===test.state.nodes[2].id')
    kb('a')
    p.wait_for_timeout(70)
    c.click()
    before=pos()
    move(p,c,-32,54)
    after=pos()
    assert after[5][0]<before[5][0] and abs((after[5][1]-before[5][1])-(after[2][1]-before[2][1]))<.02
    before=pos()
    move(p,p.locator('.cf-outline .cf-nw'),-35,-18)
    after=pos()
    assert after[5][2]>before[5][2] and abs(after[2][2]/before[2][2]-after[5][2]/before[5][2])<.0001
    n.dblclick()
    submit(p,'观察动作\n注意手腕',True)
    kb('Control+Shift+g')
    assert p.evaluate('!test.state.nodes[5].owner')
    kb('Escape')
    a.click(button='right')
    choose(p,'选择…')
    choose(p,'参考组')
    assert p.evaluate('test.state.ids.size')==2
    p.locator('.cf-dock [aria-label=排列与对齐]').click()
    choose(p,'纵向排列')
    assert pos()[0][0]==pos()[1][0] and pos()[1][1]>pos()[0][1]
    kb('Control+z')
    kb('a')
    p.wait_for_timeout(40)
    for key in ('F1','Escape'):
        kb(key);p.wait_for_timeout(80)
    p.locator('.cf-head [aria-label=画板选项]').click()
    shot(p,'options')
    opt=p.get_by_role('switch',name='新视频和 GIF 自动播放')
    assert opt.is_checked()
    assert p.locator('.cf-prefs').evaluate("""panel=>{
      const r=panel.closest('.gate-popover').getBoundingClientRect();
      return panel.querySelectorAll('input').length===3 && [...panel.querySelectorAll('input,button')].every(el=>{
        const b=el.getBoundingClientRect();return b.left>=r.left && b.right<=r.right && b.width>12 &&
          el.contains(document.elementFromPoint(b.left+b.width/2,b.top+b.height/2))
      });
    }""")
    opt.click()
    assert p.evaluate('test.state.options.autoplay===false')
    kb('Escape')
    kb('Control+i')
    wait(p,'test.state.nodes.length===11')
    assert p.evaluate('[...test.players.values()].every(x=>!x.play)')
    print('Canvas: selection modifiers, group, tags, comment, membership, resize, opacity, note following, align, import preferences passed.')


def links_checks(p):
    reset(p)
    kb=p.keyboard.press
    p.evaluate("""() => {
        const recognized={url:'https://example.com/single.mp4',title:'已识别视频',heights:[720,480]};
        recv({event:'board',what:'show',intent:{recognized}});
        recv({event:'board',what:'show',intent:{recognized}});
    }""")
    wait(p,"test.state.nodes.length===1 && document.querySelector('.cf-link strong')?.textContent==='已识别视频'")
    assert p.get_by_role('button',name='选择清晰度并下载',exact=True).is_visible()
    assert not p.evaluate("historyMessages.some(m=>['probe','download'].includes(m.op))")
    kb('Control+z')
    wait(p,'test.state.nodes.length===0')
    p.evaluate("""() => {
      window.holdDownload=true;
      const d=new DataTransfer();
      d.setData('text/plain','测试 https://example.com/first.mp4，重复 https://example.com/first.mp4。');
      document.querySelector('.cf-viewport').dispatchEvent(new ClipboardEvent('paste',{bubbles:true,clipboardData:d}));
    }""")
    wait(p,'test.state.nodes.length===1 && test.state.nodes[0].title==="已解析的公开链接"')
    assert not p.evaluate('historyMessages.some(m=>m.op==="download")')
    p.get_by_role('button',name='选择清晰度并下载',exact=True).click()
    choose(p,'720p · 下载')
    wait(p,"document.querySelector('.cf-link-detail').textContent.includes('45 秒')")
    assert p.evaluate("historyMessages.find(m=>m.op==='download').height") == 720
    shot(p,'link')
    p.locator('.cf-link').get_by_role('button',name='取消',exact=True).click()
    wait(p,"document.querySelector('.cf-link-detail').textContent.includes('已取消')")
    assert p.evaluate('test.state.nodes[0].type==="link"')
    kb('Control+s')
    p.get_by_role('button',name='继续保存').click()
    wait(p,'!test.state.dirty')
    kb('Control+o')
    wait(p,'test.state.nodes.length===1 && !test.state.ids.size && !test.state.loading')
    assert p.evaluate("historyMessages.filter(m=>m.op==='probe').length") == 1
    p.get_by_role('button',name='解析视频',exact=True).click()
    p.evaluate('window.holdDownload=false')
    p.get_by_role('button',name='选择清晰度并下载',exact=True).click()
    choose(p,'1080p · 下载')
    wait(p,"test.state.nodes[0].type==='media' && [...test.players.values()].every(x=>x.play&&x.ready)")
    kb('Control+z')
    wait(p,'test.state.nodes[0].type==="link" && !!document.querySelector(".cf-link-body")')
    kb('Control+Shift+z')
    wait(p,'test.state.nodes[0].type==="media"')
    reset(p)
    p.evaluate("""() => {
        const d=new DataTransfer();
        d.items.add(new File([new Uint8Array([137,80,78,71])], 'P.png',{type:'image/png'}));
        document.querySelector('.cf-viewport').dispatchEvent(new ClipboardEvent('paste',{bubbles:true,clipboardData:d}));
    }""")
    wait(p,"test.state.nodes.length===1 && test.state.nodes[0].name==='剪贴板.png'")
    p.locator('.cf-media').click(button='right')
    choose(p,'重新定位素材…')
    wait(p,"test.state.nodes[0].key===assetKeys[1]")
    p.evaluate("""() => {
      const d=new DataTransfer();d.setData('text/plain',Array.from({length:23},(_,i)=>'https://example.net/'+i).join(' '));
      document.querySelector('.cf-viewport').dispatchEvent(new DragEvent('drop',{bubbles:true,dataTransfer:d,clientX:700,clientY:340}));
    }""")
    wait(p,"test.state.nodes.length===21 && document.querySelectorAll('.cf-link').length===20")
    print('Links: deduplication, cancel, progress, no download on paste, no network on reopen, retry, replacement, undo, image paste, relink and 20-item cap passed.')


def offline_checks(p):
    reset(p)
    p.evaluate("test.state.tools={video:false,links:false};test.metadata.clear()")
    p.keyboard.press('Control+i')
    wait(p,"test.state.nodes.length===5 && [...test.players.values()].every(x=>x.ready)")
    p.keyboard.press('Space')
    p.locator('.cf-media').last.click()
    p.get_by_role('button',name='准备逐帧工具').click()
    p.get_by_role('button',name='取消',exact=True).click()
    assert not p.evaluate("historyMessages.some(m=>m.op==='prepare')")
    p.get_by_role('button',name='准备逐帧工具').click()
    p.get_by_role('button',name='下载并准备',exact=True).click()
    wait(p,"test.state.tools.video && test.metadata.size>=2 && test.ui.frameTotal.textContent==='/ 96'")
    assert p.evaluate("historyMessages.filter(m=>m.op==='prepare').map(m=>m.kind)")==['video']
    p.keyboard.press('Home')
    for n in (6,7):
        p.keyboard.press('ArrowRight');p.keyboard.press('k')
        wait(p,f'test.state.nodes.length==={n}')
    assert p.evaluate("""(()=>{
      const [v,a,b]=test.state.nodes.slice(-3);return v.y===a.y && b.y===v.y && b.x>a.x && a.x>v.x &&
        a.w===b.w && a.w===v.w && v.frame===3 && test.state.primary===v.id;
    })()""")
    p.keyboard.press('Control+a');p.keyboard.press('Control+c')
    wait(p,"historyMessages.filter(m=>m.op==='copy').at(-1).items.length===7")
    assert p.evaluate("historyMessages.filter(m=>m.op==='copy').at(-1).items.every(i=>i.mode==='original')")
    print('No tools: native preview, confirmation, cancellation, preparation, repeated extraction and multi-file copy passed.')


def safety_checks(p,case):
    kb=p.keyboard.press
    if case=='handoff':
        p.evaluate("""()=>{recv({event:'board',what:'capturing'});
          recv({event:'board',what:'captured',importId:-7})}""")
        p.wait_for_timeout(50)
        kb('Control+k')
        p.wait_for_timeout(50)
        assert not p.evaluate('historyMessages.some(m=>m.op==="reset")'), 'new board allowed during capture import'
        p.evaluate("""()=>recv({event:'board',what:'result',id:-7,value:{assets:[{key:assetKeys[4],name:'capture.mp4'}]}})""")
        wait(p,"test.state.nodes.length===1 && !test.state.pending")
        assert p.evaluate("test.state.nodes[0].name==='capture.mp4'")
        reset(p)
        p.evaluate("""()=>recv({event:'board',what:'result',id:-7,value:{assets:[{key:assetKeys[4],name:'expired.mp4'}]}})""")
        p.wait_for_timeout(80)
        assert p.evaluate("test.state.nodes.length===0"), 'stale capture entered a new board'
        return
    if case=='range':
        kb('Control+i')
        wait(p,'test.state.nodes.length===5 && test.metadata.size===2')
        kb('Space');kb('Escape')
        a,b=p.locator('.cf-media').nth(4),p.locator('.cf-media').nth(3)
        a.click();kb('Home');kb('Shift+ArrowRight');kb('[');kb('Shift+ArrowRight');kb(']')
        b.click(modifiers=['Shift'])
        assert p.evaluate('test.state.primary===test.state.nodes[3].id && test.state.ids.size===2')
        a.click(button='right');choose(p,'仅复制时间轴选段')
        wait(p,'historyMessages.some(m=>m.op==="copy")')
        result=p.evaluate('historyMessages.filter(m=>m.op==="copy").at(-1).items')
        assert result==[dict(key=p.evaluate('assetKeys[4]'),mode='clip',first=11,last=21)],result
        b.click(button='right');choose(p,'复制当前帧')
        assert p.evaluate("historyMessages.filter(m=>m.op==='copy').at(-1).items[0].key===assetKeys[3]")
        return
    p.evaluate("""() => {
      test.state.tools.video=false;
      window.saved={nodes:[{type:'media',id:'a',key:assetKeys[4],clip:true,a:42,b:60,frame:55,x:0,y:0,w:400,h:225}]};
    }""")
    kb('Control+o')
    wait(p,"test.state.nodes.length===1 && document.querySelector('.cf-media video')?.readyState>=1")
    p.locator('.cf-media').click()
    kb('Space')
    p.wait_for_timeout(200)
    assert p.evaluate("""(()=>{
      const v=document.querySelector('.cf-media video');return v.paused&&(
          !v.offsetWidth||getComputedStyle(v).visibility==='hidden'||!!document.querySelector('.cf-asset-state:not([hidden])')&&
          !test.players.get('a').ready);
    })()"""), 'clip exposed the untrimmed source before indexing'
    p.get_by_role('button',name='准备逐帧工具').click()
    p.get_by_role('button',name='下载并准备',exact=True).click()
    wait(p,"test.players.get('a').ready && document.querySelector('.cf-media video')?.readyState>=2")
    assert p.evaluate("""(()=>{const v=document.querySelector('.cf-media video');return v.paused&&
        Math.abs(v.currentTime-54/24)<.01 && v.offsetWidth>0 && getComputedStyle(v).visibility==='visible'})()"""), 'clip not positioned at saved frame'


def density(browser):
    for dpi in (1.25,1.5,2):
        p, errors=bootstrap(browser,dpi)
        try:
            p.keyboard.press('Control+i')
            wait(p,'test.state.nodes.length===5 && test.metadata.size===2')
            p.keyboard.press('Space')
            p.keyboard.press('Home')
            p.keyboard.press('[')
            p.keyboard.press('End')
            p.keyboard.press(']')
            for width in (1280,960,780,620):
                p.set_viewport_size({'width':width,'height':580})
                p.keyboard.press('a')
                p.wait_for_timeout(65)
                missing=p.evaluate("""[...document.querySelectorAll('.cf-head button,.cf-time-row button,.cf-time-row input')].filter(el=>el.offsetWidth).filter(el=>{
                    const r=el.getBoundingClientRect();return r.left<0||r.top<0||r.right>innerWidth||r.bottom>innerHeight||
                     !el.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2))
                }).map(el=>el.ariaLabel||el.outerHTML.slice(0,80))""")
                assert not missing, (width,dpi,missing)
            assert not errors,errors
        finally:
            p.close()
    print('Board DPI: 125%, 150% and 200%, 620 to 1280 CSS pixels, actual control positions passed.')


def safety_suite(browser):
    for case in ('range','clip','handoff'):
        p,errors=bootstrap(browser)
        try:
            safety_checks(p,case)
            assert not errors,errors
        finally:
            p.close()
    print('Sharing guards passed: explicit right-click target, private clip needs an index, capture stays on the initiating board.')


def shared_regions(browser):
    p,errors=bootstrap(browser)
    try:
        p.evaluate("""window.saved={nodes:[
            {id:'r1',type:'region',text:'左',x:-20,y:-50,w:310,h:235},
            {id:'r2',type:'region',text:'右',x:70,y:-100,w:420,h:300},
            {id:'g',type:'media',key:assetKeys[3],x:100,y:2,w:145,h:85},
            {id:'v',type:'media',key:assetKeys[4],x:286,y:0,w:191,h:107},
            {id:'i',type:'media',key:assetKeys[1],x:460,y:120,w:100,h:60}
        ]}""")
        kb=p.keyboard.press
        kb('Control+o')
        wait(p,'test.players.size===2 && [...test.players.values()].every(x=>x.ready)')
        head=p.locator('.cf-region-heading')
        original=p.evaluate('test.state.nodes.map(n=>n.x)')
        head.first.click()
        p.get_by_role('button',name='联播框内素材').click()
        wait(p,"test.players.get('g').play && !test.players.get('v').play")
        wait(p,"test.players.get('g').preview===true")
        head.last.click(modifiers=['Shift'])
        kb('Space')
        wait(p,'[...test.players.values()].every(x=>!x.play)')
        kb('Space')
        wait(p,'[...test.players.values()].every(x=>x.play)')
        move(p,head.first,36,16)
        changed=p.evaluate('test.state.nodes.map(n=>n.x)')
        assert [round(x-y,2) for x,y in zip(changed,original)]==[36,36,36,36,0]
        p.get_by_role('button',name='关闭画板').click()
        wait(p,"test.players.get('v').video.paused&&[...test.players.values()].every(x=>!x.visible&&x.play)")
        p.evaluate('recv({event:"board",what:"show",intent:{}})')
        wait(p,"!test.players.get('v').video.paused&&[...test.players.values()].every(x=>x.visible&&x.play)")
        kb('Space')
        wait(p,"test.players.get('v').video.paused&&!test.players.get('g').preview")
        kb('Control+z')
        assert p.evaluate('test.state.nodes.map(n=>n.x)')==original
        kb('Delete')
        assert p.evaluate("test.state.nodes.map(n=>n.id)")==['g','v','i']
        assert not errors,errors
    finally:
        p.close()
    print('Overlapping comments: unique followers, partial overlap, shared play, close and reopen, undo and non-destructive delete passed.')


if __name__=='__main__':
    with sync_playwright() as pw:
        browser=pw.chromium.launch(channel='chrome',headless=True)
        page,errors=bootstrap(browser)
        try:
            quick(page)
            timeline_checks(page)
            canvas_checks(page)
            links_checks(page)
            offline_checks(page)
            safety_suite(browser)
            shared_regions(browser)
            density(browser)
            if errors: raise AssertionError(errors)
        except Exception:
            shot(page,'failure')
            print('Page errors',errors[:6])
            raise
        finally:
            browser.close()
