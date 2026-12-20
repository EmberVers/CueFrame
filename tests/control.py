"""Cross-check CLI, MCP and the window against the same isolated test store."""
import json, subprocess, time, uuid
from pathlib import Path
exe = Path(__file__).resolve().parents[1]/"build/Release/CueFrameChecks.exe"
group = uuid.uuid4().hex
base = exe.parent/"check/instances"/group
base.mkdir(parents=True)
run = [str(exe), "--control", group]
flags = subprocess.CREATE_NO_WINDOW
subprocess.run(run+["--seed"], check=True, creationflags=flags)
desktop = subprocess.Popen([str(exe),"--instance",group,"4","-","0"], creationflags=flags)
mcp = subprocess.Popen(run+["--mcp"],stdin=subprocess.PIPE,stdout=subprocess.PIPE,creationflags=flags)

def live(key, expected):
    until = time.monotonic()+3
    while time.monotonic() < until:
        try:
            state = json.loads((base/f"{desktop.pid}.json").read_text())
            if state.get(key)==expected:
                return
        except (FileNotFoundError, PermissionError):
            pass
        time.sleep(.02)
    raise AssertionError(f"desktop never showed {key}={expected}")

def cli(*args, fail=False):
    p=subprocess.run(run+["--cli",*args],capture_output=True,timeout=5,creationflags=flags)
    v=json.loads(p.stdout)
    assert (p.returncode!=0)==fail and v["ok"]!=fail,(args,v)
    return v

def rpc(name, args=None, fail=False):
    query={"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":name,"arguments":args or {}}}
    mcp.stdin.write(json.dumps(query).encode()+b"\n")
    mcp.stdin.flush()
    result=json.loads(mcp.stdout.readline())["result"]
    assert bool(result.get("isError")) == fail,(name,result)
    if not fail:
        return result["structuredContent"]

def edit(action, fail=False, **kwargs):
    return rpc("cueframe_manage_history",dict(action=action,**kwargs),fail)

try:
    live("state","owner")
    desktop_status = cli("status")
    assert desktop_status["running"]
    hidden = {"settings":False,"history":False,"board":False}
    assert desktop_status["window"]["tools"] == hidden
    assert rpc("cueframe_settings")["window"]["tools"] == hidden
    help_info = cli("help")
    assert "open [bubble|settings|history|board|window]" in help_info["commands"]
    actions = ["screenshot", "record", "freeze", "pause", "finish", "draw", "recognize"]
    assert help_info["actions"] == actions
    assert desktop_status["hotkeys"]["recognize"] == "Ctrl+F2"
    assert desktop_status["keys"][6] == dict(mods=2, vk=113, label="Ctrl+F2")
    # Exercise a real 0.6.1 configuration, including an explicit clear and
    # a conflict with a recording-only key that is not currently registered.
    legacy_path = base / "data/shortcuts.json"
    legacy = [dict(mods=m, vk=k) for m,k in [(0,0),(0,0),(0,0),(3,132),(5,133),(2,113)]]
    legacy_path.write_text(json.dumps({"keys":legacy}))
    expected = dict(screenshot="", record="", freeze="", pause="Ctrl+Alt+F21", finish="Shift+Alt+F22",
                    draw="Ctrl+F2", recognize="")
    assert rpc("cueframe_settings")["hotkeys"] == expected
    cli("hotkeys","set","recognize","Ctrl+F2",fail=True)
    cli("hotkeys","clear","recognize")
    # A still-running 0.6.1 assistant rewrites the legacy file and frees Ctrl+F2.
    legacy[-1] = dict(mods=0,vk=0)
    legacy_path.write_text(json.dumps({"keys":legacy}))
    expected["draw"] = ""
    assert cli("hotkeys","list")["hotkeys"] == expected
    before = legacy_path.read_bytes()
    new = "Ctrl+Shift+Alt+F18"
    assert rpc("cueframe_set_hotkey",dict(action="recognize",binding=new))["desktop"]=="updated"
    assert legacy_path.read_bytes()==before
    assert cli("hotkeys","list")["hotkeys"] == dict(expected, recognize=new)
    cli("hotkeys","set","record",new,fail=True)
    # Preserve a custom link key when an older client temporarily claims it.
    legacy[-1] = dict(mods=7,vk=129)
    legacy_path.write_text(json.dumps({"keys":legacy}))
    assert rpc("cueframe_settings")["hotkeys"] == dict(expected,draw=new)
    legacy[-1] = dict(mods=0,vk=0)
    legacy_path.write_text(json.dumps({"keys":legacy}))
    assert rpc("cueframe_settings")["hotkeys"] == dict(expected,recognize=new)
    assert cli("hotkeys","clear","recognize")["desktop"] == "updated"
    assert rpc("cueframe_settings")["hotkeys"] == expected
    cli("open", "board --history", fail=True)
    rpc("cueframe_open", dict(view="--settings"), fail=True)
    hotkey="Ctrl+Shift+Alt+F19"
    assert cli("hotkeys","set","screenshot",hotkey)["desktop"]=="updated"
    live("ownsShot",True)
    live("shot",hotkey)
    assert rpc("cueframe_settings")["hotkeys"]["screenshot"]==hotkey
    rpc("cueframe_set_hotkey",dict(action="record",binding=hotkey),True)
    for invalid in ["Ctrl+V","F12","Ctrl+Ctrl+N","Ctrl+Alt+", "Alt+F4", "F50", "Z"]:
        cli("hotkeys","set","record",invalid,fail=True)
    assert not cli("hotkeys","list")["hotkeys"]["record"]
    rpc("cueframe_set_hotkey",dict(action="screenshot",binding=""))
    live("ownsShot",False)
    assert not cli("hotkeys","list")["hotkeys"]["screenshot"]
    changed = {"freeze":"Ctrl+Alt+Shift+F20", "pause":"Ctrl+Alt+Shift+F21", "finish":"Ctrl+Alt+Shift+F22"}
    procs=[subprocess.Popen(run+["--cli","hotkeys","set",k,v],stdout=subprocess.PIPE,creationflags=flags)
           for k,v in changed.items()]
    for p in procs:
        assert json.loads(p.communicate(timeout=5)[0])["ok"] and p.returncode==0
    current=rpc("cueframe_settings")["hotkeys"]
    assert not current["recognize"] and len(json.loads(legacy_path.read_bytes())["keys"])==6
    print("Recognition: default, legacy conflicts, rebind, clear, six-key writer compatibility passed.")
    for i,k in enumerate(changed):
        assert current[k]==f"Ctrl+Shift+Alt+F{20+i}"
    assert rpc("cueframe_set_preference",dict(key="gain",value=19))["desktop"]=="updated"
    live("gain",19)
    fps=(15,30,45,60)
    max_edge=(0,1280,1920,2560)
    mcp.stdin.write(json.dumps({"jsonrpc":"2.0","id":4,"method":"tools/list"}).encode()+b"\n")
    mcp.stdin.flush()
    tools=json.loads(mcp.stdout.readline())["result"]["tools"]
    setter = next(t for t in tools if t["name"]=="cueframe_set_hotkey")
    assert setter["inputSchema"]["properties"]["action"]["enum"] == actions
    opener = next(t for t in tools if t["name"]=="cueframe_open")
    assert opener["inputSchema"]["properties"]["view"]["enum"] == ["window","bubble","board","settings","history"]
    description=next(t["description"] for t in tools if t["name"]=="cueframe_set_preference")
    assert f"fps {'/'.join(map(str,fps))}," in description
    assert f"maxEdge {'/'.join(map(str,max_edge))}," in description
    for v in fps:
        cli("settings","set","fps",str(v))
        assert rpc("cueframe_settings")["settings"]["fps"]==v
    for v in max_edge:
        cli("settings","set","maxEdge",str(v))
        assert rpc("cueframe_settings")["settings"]["maxEdge"]==v
    before=rpc("cueframe_settings")["settings"]
    cli("settings","set","fps","61",fail=True)
    cli("settings","set","maxEdge","1921",fail=True)
    after=rpc("cueframe_settings")["settings"]
    assert after["fps"]==before["fps"]==fps[-1] and after["maxEdge"]==before["maxEdge"]==max_edge[-1]
    cli("settings","set","system","false")
    cli("settings","set","device","true",fail=True)
    cli("settings","set","retentionDays","30")
    cfg=rpc("cueframe_settings")["settings"]
    assert cfg["fps"]==60 and cfg["gain"]==19 and cfg["retentionDays"]==30 and "device" not in cfg
    print("Live desktop, CLI and MCP agree on register, clear, conflicting keys, gain, fps and retention.")
    listed=rpc("cueframe_history")
    assert listed["total"]==4 and len(cli("history","list","--limit","2")["items"])==2
    expired=cli("history","clean","--expired")
    assert expired["count"]==1 and expired["preview"]
    assert edit("clean",expiredOnly=True,apply=expired["token"])["deleted"]==1
    assert cli("history","list")["total"]==3
    regular=next(i["name"] for i in listed["items"] if not i["pinned"] and i["expires"]>time.time())
    legacy=next(i["name"] for i in listed["items"] if i["legacy"])
    preview=edit("clean")
    assert preview["count"]==1 and preview["protected"]==2
    assert cli("history","pin",regular)["pinned"]
    edit("clean",apply=preview["token"],fail=True)
    assert cli("history","clean")["count"]==0
    assert not edit("unpin",name=regular)["pinned"]
    edit("delete",name="../outside.mp4",fail=True)
    edit("clean",name=regular,fail=True)
    edit("clean",expiredOnly=True,includePinned=True,fail=True)
    new=edit("clean")
    assert cli("history","clean","--apply",new["token"])["deleted"]==1
    assert edit("delete",name=legacy)["count"]==0
    delete=cli("history","delete",legacy,"--include-pinned")
    assert edit("delete",name=legacy,includePinned=True,apply=delete["token"])["deleted"]==1
    assert rpc("cueframe_history")["total"]==1
    remaining=cli("history","clean","--include-pinned")
    assert remaining["count"]==1
    cli("history","clean","--apply",remaining["token"],fail=True)
    assert edit("clean",includePinned=True,apply=remaining["token"])["deleted"]==1
    assert not cli("history","list")["total"]
    assert [p.read_bytes() for p in (base/"data/Drafts").glob("*")]==[b"private draft"]
    print("Expired-only, pin/unpin, scope/token checks, explicit single deletion, bulk cleanup and draft protection passed.")
finally:
    mcp.stdin.close()
    mcp.wait(timeout=5)
    (base/"stop").touch()
    desktop.wait(timeout=6)
