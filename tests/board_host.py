"""Offscreen native Studio. All input media and history are generated here."""
from PIL import Image, ImageDraw
import board_scene
from pathlib import Path
import json
import subprocess
import zipfile
import shutil
import time

root = Path(__file__).resolve().parents[1]
exe = root / 'build' / 'Release' / 'CueFrameChecks.exe'
out = exe.parent / 'check' / 'board-host'
out.mkdir(parents=True, exist_ok=True)
report = out.parent / 'board-web.json'


def clean_profile():
    profile = out / 'profile'
    assert profile.resolve().parent == out.resolve() and not profile.is_symlink()
    # Multiple WebViews release their shared profile asynchronously on quit.
    deadline = time.monotonic() + 20
    while profile.exists():
        try:
            shutil.rmtree(profile)
        except OSError:
            if time.monotonic() >= deadline:
                raise
            time.sleep(.4)


def run(*args, timeout=45):
    return subprocess.run([str(arg) for arg in args], cwd=out, timeout=timeout, check=True,
                          creationflags=subprocess.CREATE_NO_WINDOW, stdout=subprocess.PIPE).stdout


def test():
    clean_profile()
    report.unlink(missing_ok=True)
    board_scene.create(out)
    img = Image.new('RGB', (400, 250), '#1d345c')
    draw = ImageDraw.Draw(img)
    for i in range(6):
        x = 30 + i*61
        y = 120 - (i-2)*(i-2)*9
        draw.ellipse((x-19, y-19, x+19, y+19), fill='#71b9ff', outline='white', width=2)
    img.save(out/'蓝色.png')
    frames = [Image.new('RGB',(192,112), c) for c in ['#c03a4c', '#33b27d', '#ffc665', '#9076ca']]
    frames[0].save(out/'动图.gif',save_all=True,append_images=frames[1:],loop=0,duration=[400,100,200,300])
    run('ffmpeg','-loglevel','error','-f','lavfi','-i','testsrc2=s=512x288:r=24:d=4',
        '-f','lavfi','-i','sine=frequency=880:sample_rate=48000:duration=4',
        '-c:a','aac','-c:v','libx264','-threads','2','-pix_fmt','yuv420p','-movflags','faststart','-y','test.mp4')
    try:
        run(exe,'--board-web',timeout=115)
    except subprocess.CalledProcessError:
        if report.is_file():
            print(report.read_text('utf-8')[-2100:])
        raise
    doc=json.loads(report.read_bytes())
    assert doc['count']==6 and not doc['errors'] and all(not ev[-1] for ev in doc['events']), doc
    with zipfile.ZipFile(out/'节奏测试.frameref') as z:
        assert len(z.namelist())==5 and not z.testzip(), z.namelist()
        manifest=json.loads(z.read('board.json'))
        clip=manifest['cueframe']['nodes'][3]
        assert clip['clip'] and (clip['a'],clip['b'])==(24,65)
    with Image.open(out/'taken.png') as im:
        assert im.size==(512,288)
    stream=json.loads(run('ffprobe','-v','error','-show_streams','-of','json','taken.mp4'))['streams']
    assert [int(s['nb_frames']) for s in stream if s['codec_type']=='video']==[42]
    assert any(s['codec_type']=='audio' and abs(float(s['duration'])-1.75)<.05 for s in stream)
    assert doc['multi']==5 and doc['independent'] is True
    streams=json.loads(run('ffprobe','-v','error','-show_streams','-of','json','片段导出.mp4'))['streams']
    assert [int(s['nb_frames']) for s in streams if s['codec_type']=='video']==[42]
    assert any(s['codec_type']=='audio' and abs(float(s['duration'])-1.75)<.05 for s in streams)
    for name in ['timeline','reopened']:
        with Image.open(out/(name+'.png')) as frame:
            rgb=frame.convert('RGB')
            colors={v:k for k,v in rgb.getcolors(2_000_000)}
            assert colors.get((29,52,92),0)>15000, 'still image occluded'
            assert sum(colors.get(c,0) for c in [(192,58,76),(51,178,125),(255,198,101),(144,118,202)])>4400, 'GIF missing'
            # WebView2 can present the YUV bars with a different color matrix
            # from the exported PNG. Require all three distinct primaries in the movie.
            area=tuple(round(f*v) for f,v in zip(doc['bars'][name],rgb.size*2))
            assert 0<=area[0]<area[2]<=rgb.width and 0<=area[1]<area[3]<=rgb.height,area
            bars=rgb.crop(area).getcolors(2_000_000)
            for index in range(3):
                dominant=sum(count for count,c in bars if c[index]>225 and sum(c)-c[index]<110)
                assert dominant>3200, (name,index,dominant,'video color bars missing')
    clean_profile()
    print('Board desktop passed: resident bubble, concurrent board, settings and history, still, GIF, 24-65 (42 frames + audio), private clipboard, save and reopen, capture return, bubble, draft.')


if __name__=='__main__':
    test()
