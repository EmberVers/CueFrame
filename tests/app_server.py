"""Check the installed plugin through Codex's local app-server, never submitting a turn."""
import json,subprocess,os,sys,threading,queue,shutil
from pathlib import Path
root=Path(__file__).resolve().parents[1]
env=dict(os.environ,CODEX_HOME=str(root/'build'/'profile'))
pipe=subprocess.Popen([shutil.which('codex'),'app-server','--listen','stdio://'],stdin=-1,stdout=-1,stderr=-1,env=env,creationflags=subprocess.CREATE_NO_WINDOW)
inbox=queue.Queue(); ids=iter(range(1,100)); errors=[]
def read(stream,func):
 for line in stream:
  func(line.decode('utf-8','replace').strip())
for s,proc in [(pipe.stdout,inbox.put),(pipe.stderr,errors.append)]:
 threading.Thread(target=read,args=(s,proc),daemon=True).start()
def emit(m):
 pipe.stdin.write((json.dumps(m)+'\n').encode());pipe.stdin.flush()
def call(method,params):
 id=next(ids);emit(dict(id=id,method=method,params=params))
 while True:
  m=json.loads(inbox.get(timeout=18))
  if m.get('id')==id:
   if m.get('error'):raise RuntimeError(m['error'])
   return m['result']
try:
 init=call('initialize',{'clientInfo':{'name':'cueframe_checks','title':'CueFrame QA','version':'1.0'},'capabilities':{'experimentalApi':True}})
 emit(dict(method='initialized'))
 print(init.get('userAgent',''))
 skills=call('skills/list',{'cwds':[str(root)],'forceReload':True})
 print('skills',[(s['name'],s['enabled']) for a in skills['data'] for s in a['skills'] if 'cueframe' in s['name']])
 info=call('plugin/read',{'marketplacePath':str(root/'.agents'/'plugins'/'marketplace.json'),'pluginName':'cueframe'})
 print('plugin',str(info.get('plugin',{}).get('mcpServers'))[:500])
 thread=call('thread/start',{'cwd':str(root),'ephemeral':True})
 tid=thread['thread']['id']
 status=call('mcpServerStatus/list',{'detail':'full','threadId':tid})
 print('servers',[i['name'] for i in status.get('data',[])])
 match=next((i for i in status['data'] if 'cueframe' in i['name']),None)
 if match is None:raise RuntimeError('Missing local plugin MCP server')
 print('tools',list(match['tools']),'resources',match['resources'])
 required={'cueframe_settings','cueframe_check_update','cueframe_set_hotkey','cueframe_set_preference','cueframe_history','cueframe_manage_history'}
 assert required.issubset(match['tools'])
 assert match['tools']['cueframe_open']['inputSchema']['properties']['view']['enum']==['window','bubble','board','settings','history']
 assert match['tools']['cueframe_manage_history']['annotations']['destructiveHint']
 print('meta',match['tools']['cueframe_panel'].get('_meta'))
 prefs=call('mcpServer/tool/call',{'threadId':tid,'server':match['name'],'tool':'cueframe_settings','arguments':{}})
 cfg=prefs['structuredContent']
 assert len(cfg['hotkeys'])==7 and 'device' not in cfg['settings']
 assert match['tools']['cueframe_set_hotkey']['inputSchema']['properties']['action']['enum'][6]=='recognize'
 assert cfg['hotkeys']['recognize']==cfg['keys'][6]['label']
 assert 'window' in cfg and cfg['running']==(cfg['window']['state']!='closed')
 assert cfg['version']==json.loads((root/'plugin/plugin.json').read_text('utf8'))['version']
 print('native settings/status OK',cfg['version'])
 v=call('mcpServer/resource/read',{'threadId':tid,'server':match['name'],'uri':match['tools']['cueframe_panel']['_meta']['ui']['resourceUri']})
 resource=v['contents'][0]['text'].replace('\r\n','\n')
 for asset in ('gate.js','gate.css','view.js','style.css'):
  assert (root/'plugin/ui'/asset).read_text('utf-8') in resource
 assert cfg['version'] in resource and '@CUEFRAME_VERSION@' not in resource
 print('resource',len(resource),'matches the G.A.T.E snapshot')
 r=call('mcpServer/tool/call',{'threadId':tid,'server':match['name'],'tool':'cueframe_panel','arguments':{}})
 print('panel',str(r)[:300])
finally:
 pipe.stdin.close()
 try:pipe.wait(timeout=3)
 except subprocess.TimeoutExpired:pipe.terminate();pipe.wait()
 print('\n'.join(x[:500] for x in errors if 'cueframe' in x.lower())[:1500])
