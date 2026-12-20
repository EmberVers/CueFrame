"""Smoke-test a trusted CueFrame release ZIP as a plain MCP client, without Codex."""
import argparse
import json
import subprocess
import tempfile
import threading
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def unpack(archive, dest):
    allowed = (ROOT / "tools/package-files.txt").read_text("utf-8-sig").splitlines()
    with zipfile.ZipFile(archive) as z:
        if sorted(z.namelist()) != sorted(allowed):
            raise ValueError("Unexpected, missing or duplicate ZIP members")
        if sum(m.file_size for m in z.infolist()) > 48 * 1024 * 1024:
            raise ValueError("Package too large")
        for m in z.infolist():
            target = (dest / m.filename).resolve()
            if (m.orig_filename != m.filename or not target.is_relative_to(dest)
                    or m.file_size > 16 * 1024 * 1024):
                raise ValueError("Invalid ZIP member")
            target.parent.mkdir(parents=True, exist_ok=True)
            with target.open("xb") as output:
                output.write(z.read(m))
    # The updater treats a repository checkout as self-contained. Exercise this
    # exact binary even when a newer CueFrame is active on the same computer.
    (dest / ".git").mkdir()
    return json.loads((dest / "plugin/plugin.json").read_text("utf-8"))["version"]


def check_mcp(exe, version):
    with subprocess.Popen([exe, "--mcp"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.DEVNULL, creationflags=subprocess.CREATE_NO_WINDOW) as proc:
        def send(method, params, request_id=None):
            msg = dict(jsonrpc="2.0", method=method, params=params)
            if request_id is not None:
                msg["id"] = request_id
            proc.stdin.write(json.dumps(msg).encode() + b"\n")
            proc.stdin.flush()
            if request_id is not None:
                reply = json.loads(proc.stdout.readline())
                assert reply["jsonrpc"] == "2.0" and reply["id"] == request_id and "error" not in reply
                return reply["result"]

        deadline = threading.Timer(15, proc.kill)
        deadline.start()
        try:
            protocol = "2025-06-18"
            hello = send("initialize", dict(protocolVersion=protocol, capabilities={},
                                            clientInfo=dict(name="stdio-smoke", version="1")), 1)
            assert hello["protocolVersion"] == protocol and "tools" in hello["capabilities"]
            assert hello["serverInfo"]["name"] == "cueframe" and hello["serverInfo"]["version"] == version
            send("notifications/initialized", {})
            tools = send("tools/list", {}, 2)["tools"]
            if tuple(map(int, version.split('.'))) >= (0, 6, 0):
                op = next(t for t in tools if t["name"] == "cueframe_open")
                expected = ["window", "bubble", "board"]
                if tuple(map(int, version.split('.'))) >= (0, 6, 1):
                    expected += ["settings", "history"]
                assert op["inputSchema"]["properties"]["view"]["enum"] == expected
            info = next(t for t in tools if t["name"] == "cueframe_settings")
            assert info["annotations"]["readOnlyHint"] is True
            reply = send("tools/call", dict(name=info["name"], arguments={}), 3)
            assert not reply.get("isError")
            status = reply["structuredContent"]
            assert status["version"] == version and "fps" in status["settings"] and "device" not in status["settings"]
            if tuple(map(int, version.split('.'))) >= (0, 6, 2):
                setter = next(t for t in tools if t["name"] == "cueframe_set_hotkey")
                assert setter["inputSchema"]["properties"]["action"]["enum"][6] == "recognize"
                assert status["hotkeys"]["recognize"] == status["keys"][6]["label"]
        finally:
            proc.stdin.close()
            code = proc.wait()
            deadline.cancel()
        assert code == 0


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("zip", type=Path, nargs="?")
    args = parser.parse_args()
    current = json.loads((ROOT / "plugin/plugin.json").read_text("utf-8"))["version"]
    with tempfile.TemporaryDirectory() as tmp:
        dest = Path(tmp).resolve() / "独立 Agent"
        dest.mkdir()
        version = unpack(args.zip or ROOT / "dist" / f"CueFrame-{current}-win-x64.zip", dest)
        assert args.zip or version == current
        exe = dest / "plugin/bin/CueFrame.exe"
        if tuple(map(int, version.split('.'))) >= (0, 5, 6):
            config = subprocess.run([exe, "--cli", "mcp-config"], capture_output=True, check=True,
                                    creationflags=subprocess.CREATE_NO_WINDOW, timeout=15)
            endpoint = json.loads(config.stdout)["mcpServers"]["cueframe"]
            assert Path(endpoint["command"]).is_absolute() and Path(endpoint["command"]).samefile(exe)
            assert endpoint["args"] == ["--mcp"]
            exe = Path(endpoint["command"])
        check_mcp(exe, version)
        result = subprocess.run([exe, "--cli", "help"], capture_output=True, check=True,
                                creationflags=subprocess.CREATE_NO_WINDOW, timeout=15)
        help_text = json.loads(result.stdout)
        assert help_text["ok"] and help_text["version"] == version
        print(f"CueFrame {version}: standalone MCP handshake, tools, read-only settings and CLI help passed.")
