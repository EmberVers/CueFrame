"""Check the native board media path with generated frame IDs, colors and synthetic audio only."""
import argparse
from array import array
import json
import math
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
import wave

ROOT = Path(__file__).resolve().parents[1]
WIDTH, HEIGHT, FPS = 144, 96, 24


def run(*cmd, body=b""):
    return subprocess.run(cmd, input=body, capture_output=True, check=True, timeout=60,
                          creationflags=subprocess.CREATE_NO_WINDOW).stdout


def ff(*args, body=b""):
    return run("ffmpeg", "-nostdin", "-v", "error", *args, body=body)


def generate(folder, video):
    raw, pcm = bytearray(), array("h")
    for n in range(1, 145):
        # Eight contrasting bars encode the one-based ID, with a distinct color below.
        row = b"".join(bytes([240 if n & (1 << bit) else 12] * (3 * WIDTH // 8)) for bit in range(8))
        raw += row * (HEIGHT // 2) + bytes((n, 40, 220 - n)) * (WIDTH * HEIGHT // 2)
        hz = 1100 if 24 <= n <= 65 else 340
        pcm.extend(int(14000 * math.sin(2 * math.pi * hz * i / 48000)) for i in range(48000 // FPS))
    sound = folder / "tone.wav"
    with wave.open(str(sound), "wb") as wav:
        wav.setparams((1, 2, 48000, 0, "NONE", ""))
        wav.writeframes(pcm.tobytes())
    ff("-f", "rawvideo", "-pix_fmt", "rgb24", "-video_size", f"{WIDTH}x{HEIGHT}", "-framerate", str(FPS),
       "-i", "pipe:0", "-i", sound, "-c:v", "libx264", "-crf", "10", "-g", "48", "-pix_fmt", "yuv420p",
       "-c:a", "aac", video, body=raw)


def frame_ids(file):
    data = ff("-i", file, "-map", "0:v:0", "-fps_mode", "passthrough", "-pix_fmt", "gray", "-f", "rawvideo", "-")
    stride = WIDTH * HEIGHT
    assert not len(data) % stride
    return [sum((data[i + 12 * WIDTH + (2 * b + 1) * WIDTH // 16] > 127) << b for b in range(8))
            for i in range(0, len(data), stride)]


def check_audio(file):
    pcm = array("h", ff("-i", file, "-map", "0:a:0", "-ac", "1", "-ar", "48000", "-f", "s16le", "-"))
    assert abs(len(pcm) - 42 * 48000 // FPS) <= 1024, "wrong selected audio duration"
    zeroes = sum(a <= 0 < b for a, b in zip(pcm, pcm[1:]))
    assert abs(zeroes - 1100 * 42 / FPS) < 15, "audio came from the wrong source interval"


def check(exe, folder):
    request, reply = folder / "job.json", folder / "reply.json"

    def invoke(file, fail=False, **kwargs):
        request.write_text(json.dumps(dict(source=str(file), **kwargs)), encoding="utf8")
        reply.unlink(missing_ok=True)
        proc = subprocess.run([exe, "--board-media", request, reply], timeout=60,
                              creationflags=subprocess.CREATE_NO_WINDOW)
        result = json.loads(reply.read_bytes())
        assert ("error" in result) == fail and proc.returncode == int(fail), result.get("error", "bad exit")
        return result

    def render(src, info, mode, first, last, name, fail=False):
        dst = folder / name
        result = invoke(src, fail, dest=str(dst), info=info, mode=mode, first=first, last=last)
        if not fail:
            assert result.get("ok") and dst.stat().st_size
        return dst

    original = folder / "编号 片段 'A' & 50% [01].mp4"
    generate(folder, original)
    info = invoke(original)
    assert info["frames"] == 144 and info["fps"] == FPS and info["duration"] == 6 and "times" not in info
    assert (info["width"], info["height"], info["audio"]) == (WIDTH, HEIGHT, True)
    for n in (1, 24, 144):
        png = render(original, info, "frame", n, n, f"图片 %d {n}.png")
        assert frame_ids(png) == [n]
    clip = render(original, info, "clip", 24, 65, "chosen.mp4")
    assert frame_ids(clip) == list(range(24, 66))
    check_audio(clip)
    nested = render(clip, invoke(clip), "clip", 4, 8, "again.mp4")
    assert frame_ids(nested) == list(range(27, 32))
    print("CFR: exact PNG and all 42 inclusive frames, matching 1100 Hz audio and nested selection passed.")

    mkv, vfr, gif = (folder / f for f in ("lossless.mkv", "irregular.mov", "animation.gif"))
    ff("-i", original, "-c:v", "ffv1", "-c:a", "copy", mkv)
    proxy = render(mkv, invoke(mkv), "proxy", 1, 144, "proxy.mp4")
    proxy_info = invoke(proxy)
    assert not proxy_info["audio"] and proxy_info["codec"] == "h264" and frame_ids(proxy) == list(range(1, 145))
    ff("-i", original, "-vf", "select='not(eq(mod(n,3),1))'", "-fps_mode", "passthrough",
       "-c:v", "libx264", "-c:a", "copy", vfr)
    ff("-i", vfr, "-fps_mode", "passthrough", "-enc_time_base:v", "1:100", gif)
    expected = [k for k in range(1, 145) if k % 3 != 2]
    for src, name in ((vfr, "segment.mp4"), (gif, "segment.gif")):
        idx = invoke(src)
        times = idx["times"]
        assert len(times) == idx["frames"] == len(expected)
        assert max(abs(t - (k - 1) / FPS) for t, k in zip(times, expected)) <= .006
        part = render(src, idx, "clip", 60, 87, name)
        assert frame_ids(part) == expected[59:87]
        result = invoke(part)
        assert abs(result["duration"] - (times[87] - times[59])) < .001
        assert len(result["times"]) == 28
        assert max(abs(t + times[59] - times[i + 59]) for i, t in enumerate(result["times"])) < .001
        assert result["gif"] == (src == gif) and result["audio"] == (src == vfr)
    print("FFV1 MKV silent H.264 proxy, VFR MOV and GIF frame identity, timestamps and final delay passed.")

    disguised = folder / "not-a-video.mp4"
    disguised.write_text("ffconcat version 1.0\nfile 'chosen.mp4'\n", encoding="ascii")
    invoke(disguised, fail=True)
    invoke(original, cancel=True, fail=True)
    assert not render(original, info, "clip", 65, 24, "bad.mp4", fail=True).exists()
    sentinel = folder / "keep.png"
    sentinel.write_bytes(b"existing")
    render(original, info, "frame", 12, 12, sentinel.name, fail=True)
    assert sentinel.read_bytes() == b"existing"
    print("Disguised playlist, cancellation, invalid interval and overwrite rejected.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=ROOT / "build/Release/CueFrameChecks.exe")
    lab = ROOT / "build/media-lab"
    lab.mkdir(exist_ok=True, parents=True)
    with TemporaryDirectory(dir=lab) as work:
        check(parser.parse_args().exe.resolve(), Path(work).resolve())
