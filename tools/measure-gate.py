"""Resolve the public Gate tokens with the same browser engine as the desktop UI."""
import json
from pathlib import Path
import sys
from playwright.sync_api import sync_playwright

ui = Path(__file__).resolve().parents[1] / "plugin" / "ui"
data = json.load(sys.stdin)
assets = {"gate.js": data["js"], "gate.css": data["css"]}
for name in ("Index.html", "app.js", "view.js", "style.css"):
    assets[name] = (ui / name).read_text(encoding="utf-8")
types = {".css": "text/css", ".html": "text/html", ".js": "application/javascript"}
origin = "https://studio.cueframe.invalid/"

def serve(route):
    name = route.request.url.removeprefix(origin)
    if name not in assets:
        route.abort()
        return
    route.fulfill(content_type=types[Path(name).suffix] + "; charset=utf-8", body=assets[name])

with sync_playwright() as pw:
    browser = pw.chromium.launch(channel="chrome", headless=True)
    page = browser.new_page()
    page.route("**/*", serve)
    page.goto(origin + "Index.html")
    values = page.evaluate(r"""({metrics,colors})=>{
        const style=getComputedStyle(document.body);
        const px=name=>Gate.tokenPixels(style,'--'+name);
        const values=Object.fromEntries(Object.entries(metrics).map(([k,n])=>[k,px(n)]));
        values.title=parseFloat(getComputedStyle(document.querySelector('.section-title')).fontSize);
        if(colors){
            const probe=document.body.appendChild(document.createElement('span'));
            const token=name=>style.getPropertyValue('--'+name).trim();
            function color(name){
                const raw=token(name);
                if(!CSS.supports('color',raw))throw Error('Invalid Gate color: '+name);
                // Resolve aliases and mixtures in the browser. Keep full alpha
                // and compensate for CSSOM truncation near half-byte values.
                probe.style.color='color(from '+raw+' srgb r g b / alpha)';
                const srgb=getComputedStyle(probe).color.match(/^color\(srgb (.+)\)$/);
                if(!srgb)throw Error('Unresolved Gate color: '+name);
                const [r,g,b,a=1]=srgb[1].split(/[ /]+/).map(Number);
                if(![r,g,b,a].every(v=>v>=0 && v<=1))throw Error('Out of gamut: '+name);
                return [...[r,g,b].map(v=>Number((255*v).toFixed(3))),a];
            }
            values.palette=Object.fromEntries(Object.entries(colors).map(([k,n])=>[k,color(n)]));
            probe.remove();
            function fraction(name){
                const raw=token(name), n=Number(raw);
                if(!raw || !(n>=0 && n<=1))throw Error('Invalid Gate fraction: '+name);
                return n;
            }
            values.disabledOpacity=fraction('disabled-opacity');
            values.pressed=fraction('button-pressed');
            const delay=token('tooltip-delay').match(/^([\d.]+)(m?s)$/);
            if(!delay || !Number.isFinite(Number(delay[1])))throw Error('Invalid Gate tooltip delay');
            values.tipDelay=Math.round(Number(delay[1])*(delay[2]==='ms'?1:1000));
        }
        // Let Gate size the actual controls, dividers, drag grip and border.
        document.body.classList.add('mini');
        document.querySelector('#bubble').hidden=false;
        const box=document.querySelector('#bubble [role=toolbar]').getBoundingClientRect();
        // The WebView reports integer CSS pixels to the native host. Round
        // outwards once, including the trailing half-pixel of a Gate border.
        values.bubbleWidth=Math.ceil(box.width);
        values.bubbleHeight=Math.ceil(box.height);
        return values;
    }""", {"metrics": data["metrics"], "colors": data.get("colors")})
    browser.close()
print(json.dumps(values))
