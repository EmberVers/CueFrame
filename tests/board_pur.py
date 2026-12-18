"""Generate synthetic PureRef 2.1 boards in memory. No user documents or external files are opened."""
import hashlib
import json
from pathlib import Path
import sqlite3
import struct
import subprocess
import uuid
import zlib

CHECKS = Path(__file__).resolve().parents[1] / "build/Release/CueFrameChecks.exe"


def qstring(text):
    raw = text.encode("utf-16-be")
    return struct.pack(">I", len(raw)) + raw


def board(raw, thumbnail=b"", version="2.1"):
    head = qstring(version) + struct.pack(">IQ", 0, len(raw)) + qstring("2.1.13")
    first = len(head) + len(qstring("0"*32)) + 4 + len(thumbnail)
    body = struct.pack(">I", len(thumbnail)) + thumbnail + raw[first:] + raw[:first]
    return head + qstring(hashlib.md5(body).hexdigest()) + body


def matrix(x, y, a=1, b=0, c=0, d=1):
    # The application stores some Qt binary variants as Unicode Latin-1 code points.
    return struct.pack(">IB9d", 80, 0, a, b, 0, c, d, 0, x, y, 1).decode("latin1")


def png():
    def chunk(tag, payload):
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", zlib.crc32(tag + payload))
    header = struct.pack(">2I5B", 64, 32, 8, 2, 0, 0, 0)
    data = zlib.compress((b"\0" + b"\xff\0\0"*64)*32)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", data) + chunk(b"IEND", b"")


def scene():
    db = sqlite3.connect(":memory:")
    db.executescript("""
        PRAGMA application_id=0x3812c3fe;
        PRAGMA user_version=200101;
        CREATE TABLE items(id INTEGER PRIMARY KEY, parent, z, name, transform BLOB);
        CREATE TABLE images(id INTEGER PRIMARY KEY, source_type, data BLOB, width, height, source);
        CREATE TABLE items_images(id INTEGER PRIMARY KEY, image, image_transform BLOB, playback_speed);
        CREATE TABLE items_groups(id INTEGER PRIMARY KEY);
        CREATE TABLE items_notes(id INTEGER PRIMARY KEY, text, fixed_size BLOB);
        INSERT INTO items_groups VALUES (4);
        INSERT INTO images VALUES (2,2,NULL,64,32,'https://invalid.invalid/external.png');
    """)
    db.executemany("INSERT INTO items VALUES (?,?,?,?,?)", [
        (1, -1, 1, "red", matrix(100, 200)),
        (2, 4, 3, "copy", matrix(5, 8, 0, 1, -1, 0)),
        (3, -1, 2, "mirror", matrix(50, 50, -1)),
        (4, -1, 0, "group", matrix(18, 25, 2, 0, 0, 2)),
        (5, -1, 4, "note", matrix(15, 25)),
        (6, -1, 5, "external", matrix(0, 0)),
        (7, -1, 6, "drawing", matrix(0, 0)),
    ])
    db.execute("INSERT INTO images VALUES (1,1,?,64,32,NULL)", (png(),))
    db.executemany("INSERT INTO items_images VALUES (?,?,?,?)",
                   [(i, 2 if i == 6 else 1, matrix(-32, -16), 1.25) for i in (1, 2, 3, 6)])
    db.execute("INSERT INTO items_notes VALUES (5,?,?)", (
        "<html><head><style>body{color:red}</style></head><body><p>蓝 &amp; Ω</p><p>&#x1F600;</p></body></html>",
        struct.pack(">IB2d", 22, 0, 160, 80)))
    db.commit()
    return db


def run(exe, payload, fail=False):
    token = uuid.uuid4().hex
    path = exe.parent / "check/board-pur" / token / "input.pur"
    path.parent.mkdir(parents=True)
    try:
        path.write_bytes(payload)
        result = subprocess.run([str(exe), "--board-pur", token], timeout=12, capture_output=True,
                                creationflags=subprocess.CREATE_NO_WINDOW)
        assert path.read_bytes() == payload, "import modified source"
        report = json.loads(result.stdout)
        assert result.returncode == int(fail) and ("error" in report) == fail, report
        return report
    finally:
        path.unlink(missing_ok=True)
        path.parent.rmdir()


def test(exe=CHECKS):
    db = scene()
    raw = db.serialize()
    payload = board(raw, b"small thumbnail")
    result = run(exe, payload)
    assert result["skipped"] == 2
    rows = result["items"]
    assert [i["name"] for i in rows] == ["red", "mirror", "copy", "note"]
    assert all(i["size"] == len(png()) and i["type"] == ".png" and i["speed"] == 1.25 for i in rows[:3])
    assert [[i[k] for k in ("x", "y", "w", "h", "angle")] for i in rows] == [
        [68, 184, 64, 32, 0], [18, 34, 64, 32, 0], [-36, 9, 128, 64, 90], [15, 25, 160, 80, 0]]
    assert rows[1]["flipX"] and not rows[1]["flipY"]
    assert rows[3]["text"] == "蓝 & Ω\n😀" and not rows[3]["size"]
    for broken in (payload[:60], payload[:-1], payload[:-1] + bytes([payload[-1] ^ 1]),
                   board(raw, version="1.1"), board(raw[:68] + bytes(4) + raw[72:])):
        run(exe, broken, True)
    db.close()
    for mutation in (
        "UPDATE items SET parent=2 WHERE id=4",
        "UPDATE items SET transform=X'0012' WHERE id=2",
        "UPDATE images SET width=9999999999",
        "DROP TABLE items_notes; CREATE VIEW items_notes AS SELECT 5 AS id,'note' AS text,NULL AS fixed_size",
        "WITH RECURSIVE t(i) AS (VALUES(8) UNION ALL SELECT i+1 FROM t WHERE i<4097) "
        "INSERT INTO items SELECT i,-1,i,'overflow',NULL FROM t"
    ):
        db = scene()
        db.executescript(mutation)
        run(exe, board(db.serialize()), True)
        db.close()
    print("PureRef 2.1: layout, parent transforms, note text, shared media, external links and 10 rejects passed.")


if __name__ == "__main__":
    test()
