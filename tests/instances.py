"""Use only isolated, hidden CueFrameChecks windows. No real windows or files."""
import json, subprocess, time, uuid
from pathlib import Path
binary = Path(__file__).resolve().parents[1]/"build/Release/CueFrameChecks.exe"
group = uuid.uuid4().hex
out = binary.parent/"check/instances"/group
out.mkdir(parents=True)
handoff = out/"data/Handoff"
handoff.mkdir(parents=True)
all_processes = []

def run(version, key="-", draft=False):
    proc = subprocess.Popen([str(binary), "--instance", group, str(version), key, str(int(draft))],
                            creationflags=subprocess.CREATE_NO_WINDOW)
    all_processes.append(proc)
    return proc

def state(p):
    try:
        return json.loads((out/f"{p.pid}.json").read_text("utf-8"))
    except (FileNotFoundError, PermissionError):
        return {}

def ticket():
    key = uuid.uuid4().hex
    (handoff/f"{key}.json").write_text('{"state":"pending","mode":"home"}')
    return key

def wait(test):
    deadline = time.monotonic() + 9
    while not test():
        if time.monotonic() > deadline:
            raise AssertionError([(p.pid, p.poll(), state(p)) for p in all_processes])
        time.sleep(.025)

def single():
    live = [p for p in all_processes if p.poll() is None]
    assert len(live) == 1
    assert state(live[0])["state"] == "owner"
    return live[0]

try:
    burst = [run(4) for _ in range(7)]
    wait(lambda: sum(p.poll() == 0 for p in burst) == 6)
    owner = single()
    assert sum(state(p)["state"] == "owner" for p in burst) == 1
    a,b = ticket(),ticket()
    assert run(4,a).wait(timeout=5)==0
    wait(lambda: state(owner).get("ticket")==a)
    assert run(3,b).wait(timeout=5)==0
    wait(lambda: state(owner).get("ticket")==b)
    assert json.loads((handoff/f"{a}.json").read_text())["state"]=="closed"
    assert owner == single()
    old_link = run(1)
    assert old_link.wait(timeout=4) == 0 and state(old_link)["version"] == 1
    assert single() == owner
    upgraded = run(5,draft=True)
    wait(lambda: owner.poll()==0 and state(upgraded).get("draft"))
    assert single()==upgraded
    busy=ticket()
    assert run(5,busy).wait(timeout=5)==0
    assert json.loads((handoff/f"{busy}.json").read_text())["state"]=="busy"
    # The signed-in user may have started a draft while the package downloaded.
    refused=run(6,'upgrade')
    assert refused.wait(timeout=6)==0
    wait(lambda: (out/'retained.json').exists())
    assert single()==upgraded and state(upgraded)['draft']
    next_owner = run(6)
    time.sleep(.6)
    assert upgraded.poll() is None and state(upgraded)["draft"] and not state(next_owner)
    (out/"save").touch()
    wait(lambda: upgraded.poll()==0 and state(next_owner).get("version")==6)
    assert single()==next_owner
    stranger=run(7,'uninvited')
    assert stranger.wait(timeout=6)==0 and single()==next_owner
    failed=run(7,'start-failed')
    assert failed.wait(timeout=6)==0
    wait(lambda: json.loads((out/'retained.json').read_text())['pid']==failed.pid)
    assert single()==next_owner
    current=run(7,'upgrade')
    wait(lambda: next_owner.poll()==0 and state(current).get('version')==7)
    assert single()==current
    print('Update handoff rejected unknown and busy candidates, survived failed startup, then transferred ownership.')
    assert [p.read_bytes() for p in (out/"data/Clips").glob("*.png")]==[b"synthetic draft"]
    print("7 concurrent starts -> 1 owner; two panel handoffs, downgrade refusal, legacy shortcut, upgrade, busy and draft preservation passed")
finally:
    (out/"save").touch()
    (out/"stop").touch()
    for p in all_processes:
        try:
            p.wait(timeout=7)
        except subprocess.TimeoutExpired:
            p.kill()
            p.wait()
            raise
