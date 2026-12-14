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
    values = page.evaluate("""metrics=>{
        const style=getComputedStyle(document.body);
        const px=name=>Gate.tokenPixels(style,'--'+name);
        const values=Object.fromEntries(Object.entries(metrics).map(([k,n])=>[k,px(n)]));
        values.title=parseFloat(getComputedStyle(document.querySelector('.section-title')).fontSize);
        // Let Gate size the actual controls, dividers, drag grip and border.
        document.body.classList.add('mini');
        document.querySelector('#bubble').hidden=false;
        const box=document.querySelector('#bubble [role=toolbar]').getBoundingClientRect();
        values.bubbleWidth=box.width;
        values.bubbleHeight=box.height;
        return values;
    }""", data["metrics"])
    browser.close()
print(json.dumps(values))
