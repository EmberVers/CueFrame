"""Exercise CueFrame board storage across processes, without using a real profile or downloaded media."""
import argparse
from contextlib import contextmanager
from hashlib import sha256
import json
from pathlib import Path
import select
import shutil
import socket
import subprocess
import uuid
from zipfile import ZIP_DEFLATED, ZIP_STORED, ZipFile

ROOT = Path(__file__).resolve().parents[1]
# 96 tiny alternating frames. Generate the GIF independently of the host and FFmpeg.
GIF = (b"GIF89a\x01\x00\x01\x00\x80\x00\x00\x00\x00\xff\xff\x00\x00"
       + b"".join(b"\x21\xf9\x04\x00\x04\x00\x00\x00\x2c\x00\x00\x00\x00\x01\x00\x01\x00\x00"
                  b"\x02\x02" + bytes([0x44 + 8 * (i % 2), 1, 0]) for i in range(96)) + b";")
KEY = sha256(GIF).hexdigest() + ".gif"


@contextmanager
def profile(exe):
    parent = exe.parent / "check" / "board-storage"
    token = uuid.uuid4().hex
    directory = parent / token
    directory.mkdir(parents=True)

    def invoke(action, fail=False, **kwargs):
        request = dict(action=action, **kwargs)
        (directory / "job.json").write_text(json.dumps(request, ensure_ascii=False), encoding="utf8")
        proc = subprocess.run([exe, "--board-storage", token], capture_output=True, timeout=20,
                              creationflags=subprocess.CREATE_NO_WINDOW)
        assert proc.returncode == int(fail), (action, proc.returncode, proc.stdout[:200])
        reply = json.loads(proc.stdout)
        assert (isinstance(reply, dict) and "error" in reply) == fail
        return reply

    try:
        yield directory, directory / "画板 副本.frameref", invoke
    finally:
        if directory.resolve() == parent.resolve() / token:
            shutil.rmtree(directory)


def portable(exe, url):
    with profile(exe) as (work, board, call):
        first = work / "镜头 甲.GIF"
        other = work / "副本 一.gif"
        first.write_bytes(GIF)
        other.write_bytes(GIF)
        assert call("ingest") == dict(key=KEY, name=first.name, kind="gif", missing=False)
        first.unlink()
        other.unlink()
        a = dict(type="media", id="a", x=-15, y=3, w=87, h=82, name=first.name, group="组 甲", key=KEY,
                 clip=True, a=24, b=65, frame=26, speed=.5, loop=False, tag="起跳", angle=30, flipX=True)
        a.update({"in": 28, "out": 51})
        b = dict(a, id="b", x=120, a=27, b=31, frame=31, tag="落地")
        b.update({"in": None, "out": None})
        note = dict(type="note", id="n", x=5, y=-70, w=90, h=66, owner="a", text="第 26 帧\n抬手", color="#ff8822")
        region = dict(type="region", id="r", x=-21, y=-80, w=330, h=213, text="动作 对照",
                      opacity=35, color="#123456")
        link = dict(type="link", id="l", url=url, title="保留链接", x=311, y=1, w=150, h=77)
        doc = dict(v=1, nodes=[region, a, b, note, link], camera=dict(x=17, y=-8, z=1.75),
                   options=dict(native=False, autoplay=False, strict=True, top=True))
        assert call("save", doc=doc)
        note["text"] += "！"
        assert call("save", doc=doc)
        saved = board.read_bytes()
        with ZipFile(board) as z:
            manifest = json.loads(z.read("board.json"))
            assert manifest["version"] == 5 and manifest["portable"] is True
            row, sub, annotation, card = manifest["items"]
            assert row["clip"] == {"first": 23, "last": 64} and row["frame"] == 2
            assert sub["clip"] == {"first": 26, "last": 30} and sub["frame"] == 4
            assert card["link"] == dict(url=url, title=link["title"])
            assert annotation["note"] == note["text"] and manifest["regions"][0]["title"] == region["text"]
            name = row["source"]
            assert name == sub["source"] and name.startswith("media/")
            assert sorted(z.namelist()) == ["board.json", name] and z.read(name) == GIF
            assert work.name not in json.dumps(manifest, ensure_ascii=False)
        with profile(exe) as (clean, copy, reopen):
            copy.write_bytes(saved)
            assert reopen("open") == doc
            assert (clean / "profile/Boards/Media" / KEY).read_bytes() == GIF
        draft = dict(doc, camera=dict(x=500, y=3, z=.25))
        assert call("remember", doc=draft, dirty=True)
        restored = call("restore")
        assert restored["doc"] == draft and restored["dirty"] is True and Path(restored["file"]) == board
        replacement = dict(doc, nodes=[a])
        call("save", fail=True, doc=replacement, during=True)
        assert board.read_bytes()==saved and not list(work.glob('*.tmp'))
        call("save", fail=True, doc=replacement, cancel=True)
        assert board.read_bytes() == saved
        call("save", fail=True, doc=dict(doc, nodes=[dict(a, key="0" * 64 + ".gif")]))
        assert board.read_bytes() == saved
        # Windows denies replacement while a reader holds the destination without FILE_SHARE_DELETE.
        with board.open("rb"):
            call("save", fail=True, doc=replacement)
        assert board.read_bytes() == saved and not list(work.glob("*.tmp"))
        assert call("restore")["doc"] == draft
    print("Portable save/reopen, deduplication, draft, canceled/failed saves and locked destination passed.")


def bundle(board, doc, name, compression=ZIP_DEFLATED):
    with ZipFile(board, "w", compression) as z:
        z.writestr("board.json", json.dumps(doc, ensure_ascii=False))
        z.writestr(name, GIF)


def interchange(exe, url):
    with profile(exe) as (work, board, call):
        # Independent v5 producer. No CueFrame payload, and no use of the native writer.
        name = "media/镜头 蓝色.gif"
        base = dict(uid="origin", name="动画", source=name, embedded=True, width=140, height=80,
                    x=-20, y=50, group="组甲", tag="素材", speed=1.5, loop=False, clip=[23, 64], frame=2)
        doc = dict(version=5, portable=True, items=[
            base, dict(base, uid="copy", clip=dict(first=26, last=30), frame=4),
            dict(uid="pin", note="注意时间", owner="origin", tint="#101010"),
            dict(uid="link", link=dict(url=url, title="未下载"))],
            regions=[dict(x=-30, y=0, w=300, h=150, title="比较", color="#f01234", opacity=52)])
        bundle(board, doc, name)
        region, a, b, note, link = call("open")["nodes"]
        assert a["key"] == b["key"] == KEY and a["clip"] and b["clip"]
        assert (a["a"], a["b"], a["frame"], b["a"], b["b"], b["frame"]) == (24, 65, 26, 27, 31, 31)
        assert (a["x"], a["w"], a["speed"], a["loop"], a["tag"], a["group"]) == (-20, 140, 1.5, False, "素材", "组甲")
        assert region["type"] == "region" and region["text"] == "比较" and region["opacity"] == 52
        assert note["type"] == "note" and note["owner"] == a["id"] and note["text"] == "注意时间"
        assert link["type"] == "link" and link["url"] == url and link["title"] == "未下载"
        assert (work / "profile/Boards/Media" / KEY).read_bytes() == GIF

    with profile(exe) as (work, board, call):
        external = work / "外部 文件.gif"
        external.write_bytes(GIF)
        old = dict(version=1, items=[dict(source=str(external)), dict(source=str(work / "不存在.gif"))])
        board.write_text(json.dumps(old), encoding="utf8")
        items = call("open")["nodes"]
        assert [n["name"] for n in items] == [external.name, "不存在.gif"]
        assert all(n["missing"] and "key" not in n for n in items)
        assert not (work / "profile/Boards/Media" / KEY).exists() and external.read_bytes() == GIF
        board.write_bytes(b"PK\x03\x04truncated")
        call("open", fail=True)
        board.write_bytes(b'{"items":[],"unused":'+b'['*70+b'0'+b']'*70+b'}')
        call("open",fail=True)
        bundle(board, doc, name, ZIP_STORED)
        board.write_bytes(board.read_bytes().replace(GIF, b"X" + GIF[1:]))
        call("open", fail=True)
        for bad in ("../escape.gif", "media/../../escape.gif", r"media\..\escape.gif", "/root.gif", "C:/abs.gif"):
            bundle(board, dict(version=5, items=[dict(source=bad)]), bad)
            call("open", fail=True)
        assert not (work.parent / "escape.gif").exists()
    print("Independent FrameRef v5, old external references, corrupt ZIP/CRC and unsafe paths passed.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=ROOT / "build/Release/CueFrameChecks.exe")
    exe = parser.parse_args().exe.resolve()
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        listener.listen()
        url = f"http://127.0.0.1:{listener.getsockname()[1]}/do-not-contact"
        portable(exe, url)
        interchange(exe, url)
        assert not select.select([listener], [], [], 0)[0], "loading the board contacted the saved link"
    print("Saved links remained offline.")
