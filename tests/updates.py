"""Exercise the release ZIP and updater with a fresh, per-run native data root."""
from pathlib import Path
from hashlib import sha256
import json
import subprocess
import sys
import warnings
import zipfile

root = Path(__file__).resolve().parents[1]
plugin = root / 'plugin'
version = json.loads((plugin / 'plugin.json').read_text('utf8'))['version']
checks = root / 'build/Release/CueFrameChecks.exe'
fixture = checks.parent / 'check/update-checks'
fixture.mkdir(parents=True, exist_ok=True)
online = '--online' in sys.argv
if not online:
    name = f'CueFrame-{version}-win-x64.zip'
    archive = root / 'dist' / name
    data = archive.read_bytes()
    (fixture / 'good.zip').write_bytes(data)
    with zipfile.ZipFile(archive) as src:
        expected = (root / 'tools/package-files.txt').read_text('utf8').splitlines()
        assert src.namelist() == expected
        entries = {k: src.read(k) for k in expected}
        assert all(content == (root / path).read_bytes() for path,content in entries.items())
        assert not any(('/fonts/' in k or k.endswith(('.pdb','.woff2','.mp4','.env'))) for k in expected)
        assert set(json.loads(entries['plugin/assets/gate-source.json'])) == {'id','output'}
    base = 'https://github.com/EmberVers/CueFrame/releases/'
    asset = dict(name=name,state='uploaded',size=len(data),digest='sha256:'+sha256(data).hexdigest(),
                 browser_download_url=base+'download/v'+version+'/'+name)
    feed = dict(tag_name='v'+version,html_url=base+'tag/v'+version,draft=False,prerelease=False,assets=[asset])
    (fixture/'release.json').write_text(json.dumps(feed), 'utf8')
    for key in ['traversal','duplicate','mismatch','missing']:
        files = list(entries.items())
        if key == 'traversal':
            files[-1] = ('../../escaped.txt', b'invalid')
        elif key == 'duplicate':
            files[-1] = files[0]
        elif key == 'missing':
            files.pop()
        else:
            files = [(k,b'{"name":"cueframe","version":"1.0.0"}' if k=='plugin/plugin.json' else v) for k,v in files]
        with zipfile.ZipFile(fixture / (key+'.zip'),'w',zipfile.ZIP_DEFLATED) as dst, warnings.catch_warnings():
            warnings.filterwarnings('ignore',message='Duplicate name:')
            for k,v in files:
                dst.writestr(k,v)
    (fixture/'broken.zip').write_bytes(data[:73])
mode = 'update-online' if online else 'update-test'
result = subprocess.run([str(checks),'--'+mode],timeout=120,creationflags=subprocess.CREATE_NO_WINDOW)
report = json.loads((checks.parent/'check'/(mode+'.json')).read_text('utf8'))
print(report)
assert result.returncode == 0 and 'error' not in report,report
if not online or report.get('download') == version:
    assert report['validated']
if not online:
    assert report['development'] and report['desktopInstall']
    def relay(mode, body=b''):
        proc = subprocess.run([str(checks),'--relay-'+mode], input=body, capture_output=True,
                              timeout=15, creationflags=subprocess.CREATE_NO_WINDOW)
        assert proc.returncode==0, (mode,proc.returncode,proc.stderr)
        return json.loads(proc.stdout)
    assert relay('cli')['version']==version
    query = dict(jsonrpc='2.0',id=1,method='tools/list',params={})
    tools = relay('mcp',json.dumps(query).encode()+b'\n')['result']['tools']
    assert 'cueframe_check_update' in {t['name'] for t in tools}
    print('Cold start relayed CLI and MCP over stdio to the verified packaged binary.')
elif '--require-current' in sys.argv:
    assert report['download']==version and report.get('validated'),report
