"""Validate the exported media, not the event model. FFmpeg is a test reader only."""
from pathlib import Path
import cv2, json, numpy as np, re, subprocess
folder=Path(__file__).resolve().parents[1]/'build/Release/check'
def load(name):
 return json.loads((folder/(name+'.json')).read_text('utf8'))
def data(mp4):
 return json.loads(subprocess.check_output(['ffprobe','-loglevel','error','-show_entries','stream=codec_name,start_time,avg_frame_rate,duration,width,height','-of','json',mp4]))
def decode(mp4):
 return np.frombuffer(subprocess.check_output(['ffmpeg','-loglevel','error','-i',mp4,'-f','f32le','-ar','48000','-ac','1','-']),dtype='<f4')
def inspect(tag):
 info=load(tag);fps=info['fps'];mp4=info['file'];streams=data(mp4)['streams']
 assert [s['codec_name'] for s in streams]==['h264','aac']
 video,audio=streams
 assert video['avg_frame_rate']==f'{fps}/1'
 assert abs(float(video['duration'])-12)<.002
 assert abs(float(audio['duration'])-12)<.050
 samples=decode(mp4)
 input_audio=np.fromfile(folder/'line.f32',dtype='<f4')
 wall_to_media=np.concatenate((input_audio[:48000*7],input_audio[48000*10:48000*15]))
 corr=np.fft.irfft(np.fft.rfft(samples,2**21)*np.fft.rfft(wall_to_media,2**21).conj())
 delay=np.argmax(corr);delay=int(delay if delay<2**20 else delay-2**21)
 assert abs(delay)<4800,delay
 # Measure the exported pulse locations in the audible stream and in video frames, independently.
 n=0;captures=[];pulses=[];v=cv2.VideoCapture(mp4)
 while True:
  ok,img=v.read()
  if not ok:break
  if img.shape[1]!=960:img=cv2.resize(img,(960,540))
  if np.mean(img[460:500,850:880])>145:
   if not pulses or n-pulses[-1]>fps//3:pulses.append(n)
  if n in [fps*2,int(fps*3.4),int(fps*4.3),int(fps*5.25),int(fps*6.2),int(fps*8)]:
   captures.append(img)
  n+=1
 v.release()
 assert n==fps*12,n
 def mad(i,j,box):
  a,b,c,d=box
  return cv2.absdiff(captures[i][a:b,c:d],captures[j][a:b,c:d]).mean()
 assert mad(0,1,(110,437,425,903))>1
 assert mad(1,4,(110,437,425,903))<1
 assert mad(4,5,(110,437,425,903))>1
 y=170+int(load('challenge')['row'])*109
 assert mad(1,2,(y-45,y+45,55,290))>4
 assert mad(2,3,(y-45,y+45,55,290))>4
 assert mad(3,4,(y-60,y+48,263,435))>3
 assert len(pulses)==3,pulses
 offsets=[]
 for f,t in zip(pulses,(2.88,6.85,11.48)):
  start=int(48000*(t-.04));end=int(48000*(t+.13))
  hits=np.where(np.abs(samples[start:end])>.105)[0]
  assert len(hits)>100
  audio_time=(hits[0]+start)/48000
  offsets.append(round(1000*(audio_time-f/fps-float(video['start_time'])),2))
 assert max(abs(x) for x in offsets)<70,offsets
 summary=dict(mode=tag,frames=n,audioDelayMs=round(delay/48,2),offsetsMs=offsets,peak=round(float(np.max(np.abs(samples))),3),
  inputDb=round(float(20*np.log10(np.max(np.abs(wall_to_media[0:48000*2])))),1),
  outputDb=round(float(20*np.log10(np.max(np.abs(samples[0:48000*2])))),1),bytes=info['bytes'])
 assert summary['peak']<1.0 and summary['outputDb']-summary['inputDb']>=8,summary
 print(summary)
 return summary
def check_overlay():
 ui=load('desktop')
 assert ui['shotInRelay'] and ui['readyInRelay'] and ui['annotated'] and ui['palette']
 assert ui['sound']['missing']['warning']=='fixture device unavailable'
 for key in ('quiet','mixed','system'):
  report=ui['sound'][key]
  assert not report['warning'] and not report['heard'],report
  assert [s['codec_name'] for s in data(report['file'])['streams']]==['h264','aac']
  peak=float(np.abs(decode(report['file'])).max())
  assert peak<.0001 if key=='quiet' else peak>.001,(key,peak)
  print({'take':key,'peak':round(peak,5),'warning':report['warning']})
 png=cv2.imread(str(folder/'annotated.png'))
 assert png is not None and png.shape==(215,369,3)
 diff=(png!=[84,40,25]).any(axis=2)
 assert diff[88:93,80:255].any(axis=0).all()
 assert not diff[:80].any() and not diff[100:].any()
 assert not diff[:,:40].any() and not diff[:,315:].any()
 video,=data(ui['capture']['file'])['streams']
 assert ui['oneTakeFps']==45 and video['avg_frame_rate']=='45/1'
 assert (video['width'],video['height'])==(900,560)
 print({'shot':'369x215','fps':ui['oneTakeFps'],'palette':ui['palette']})
 assert ui['brush']
 check_ink_timing(ui['inkMovie'])
 check_toolbar_toggle(ui['toolbarToggle'])
 check_toolbar_palette(ui['toolbarPalette'])
def check_ink_timing(path):
 # Read actual encoded pixels, independently of the editor's history and timers.
 movie=cv2.VideoCapture(path)
 rows=[]
 try:
  while True:
   ok,f=movie.read()
   if not ok:break
   rows.append(f[:,90:420].mean(axis=(1,2)))
 finally:
  movie.release()
 rows=np.asarray(rows)
 assert rows.shape==(45,192)
 assert 110<rows[0,56]<137 and 15<=(rows[0,:96]>65).sum()<=20
 assert 70<rows[23,56]<90 and np.all(rows[30:,:96]<48)
 assert rows[:,136].min()>220 and 3<=(rows[0,96:]>100).sum()<=5
 print({'alphaAndLifetimeFrames':len(rows)})
def check_toolbar_palette(report):
 # Exercise the preflight switch and the live palette, including the floating
 # label. The frozen background must still be clean when the switch goes off.
 movie=cv2.VideoCapture(report['file'])
 frames=[]
 while True:
  ok,img=movie.read()
  if not ok:break
  frames.append(img)
 movie.release()
 assert len(frames)==report['frames'] and len(frames)>20
 def has_bar(frame):
  return (frame.max(axis=2)<95).sum()>8000
 # Compare the encoded pixels with the exported G.A.T.E tooltip tokens.
 # The previous theme used the orange recording accent for the background.
 tokens=(Path(__file__).resolve().parents[1]/'src/gate_tokens.h').read_text('utf8')
 def bgr(name):
  match=re.search(r'\b'+name+r' = 0xff([0-9a-f]{6})u;',tokens)
  assert match, name
  return np.array(list(bytes.fromhex(match[1]))[::-1],dtype=np.int16)
 bg,ink=bgr('tipBg'),bgr('tipInk')
 def hint_area(frame):
  band=frame[186:211].astype(np.int16)
  if (np.abs(band-ink)<22).all(axis=2).sum()<10:return 0
  return (np.abs(band-bg)<16).all(axis=2).sum()
 assert has_bar(frames[0]) and not has_bar(frames[-1])
 hints=[n for n,f in enumerate(frames) if hint_area(f)>140]
 assert len(hints)>=4 and hints[0]>0 and hints[-1]<len(frames)-5,hints
 palette=frames[hints[len(hints)//2]]
 # The 512px-wide recording fits the popover above the bottom strip. Assert
 # separate vertical bands for the tooltip, swatches and undisturbed toolbar.
 b,g,r=cv2.split(palette[212:243].astype(np.int16))
 assert ((b>170)&(b-r>70)).sum()>22 and ((g>150)&(g-r>55)).sum()>22
 assert has_bar(palette[244:280])
 base=frames[0][244:280].astype(np.int16)
 assert np.abs(base[:,330:]-palette[244:280,330:].astype(np.int16)).mean()<6
 assert np.abs(frames[-1].astype(np.int16)-[232,215,193]).max()<30
 assert cv2.imwrite(str(folder/'toolbar-palette.png'),palette)
 print({'toolbarOnFirstFrame':True,'paletteHintFrames':len(hints)})
def check_toolbar_toggle(report):
 # An opaque, uniform still makes even a leaked selection outline detectable.
 mp4=report['file']
 video,=data(mp4)['streams']
 assert video['codec_name']=='h264' and (video['width'],video['height'])==(512,288),video
 v=cv2.VideoCapture(mp4)
 frames=[];runs=[]
 try:
  while True:
   ok,img=v.read()
   if not ok:break
   n=len(frames)
   assert img.shape==(288,512,3),(n,img.shape)
   dark=(img.max(axis=2)<95).astype(np.uint8)
   backdrop=np.abs(img.astype(np.int16)-[232,215,193]).max(axis=2)
   if not dark.any():
    assert backdrop.max()<30,(n,'residual overlay',backdrop.max())
    state='off'
   else:
    x,y,w,h=cv2.boundingRect(dark)
    assert 5<=x<=20 and 5<=512-x-w<=20 and 26<=h<=40,(n,x,y,w,h)
    assert 5<=min(y,288-y-h)<=20,(n,'not docked to a vertical edge',y,h)
    state='top' if y<144 else 'bottom'
    assert backdrop[64:-64].max()<30,(n,'unexpected content in center')
    # Check both ends of the scaled bar: the live dot and the stop button.
    b,g,r=cv2.split(img[y:y+h,x:x+w].astype(np.int16))
    orange=(r>160)&(r-g>40)&(g-b>18)
    assert orange[:,:w//10].sum()>=2 and orange[:,-w//10:].sum()>100,(n,'toolbar end cropped')
   if not runs or runs[-1][0]!=state:runs.append([state,n,0])
   runs[-1][2]+=1
   frames.append(img)
 finally:
  v.release()
 assert len(frames)==report['frames'] and [s for s,_,_ in runs]==['off','top','bottom','off'],runs
 assert min(count for _,_,count in runs)>=4,runs
 for name,(_,start,count) in zip(('before','top','bottom','after'),runs):
  assert cv2.imwrite(str(folder/f'toolbar-toggle-{name}.png'),frames[start+count//2])
 print({'toolbarToggle':runs,'frames':len(frames)})
def check_capture_filter():
 relay=load('affinity')
 assert 'error' not in relay,relay.get('error')
 assert relay['visibleInRelay'] and relay['privateFilter'] and relay['excluded']
 # Verify the exported file independently from the RGB checks in the capture worker.
 v=cv2.VideoCapture(relay['file'])
 n=0
 while True:
  ok,img=v.read()
  if not ok:break
  b,g,r=img[120:136,120:136].mean((0,1))
  assert r<65 and ((g>130 and b<135) if n<4 else (b>145 and g<110)),(n,b,g,r)
  assert (img[38,125,2]>180)==(n>=4),n
  assert not ((img[:,:,2]>185)&(img[:,:,1]>115)&(img[:,:,0]<95)).any()
  n+=1
 v.release()
 assert n==8,n
 print({'verifiedFilteredFrames':n})
 check_duplex(relay)
def check_duplex(relay):
 # Exact synthetic colors before encoding. The remaining worker must advance
 # by another four frames after its peer has stopped and released its sampler.
 for order,lanes in relay['duplex'].items():
  assert lanes['main']==[0x21ac65]*4+[0x1544bd]*4+([0x21ac65]*4 if order=='observerFirst' else []),lanes
  assert lanes['observer']==[0xff873e]*4+[0x40b7f5]*4+([0xff2222]*4 if order=='mainFirst' else []),lanes
 assert set(relay['duplex'])=={'observerFirst','mainFirst'}
 mp4=relay['observerFile']
 video,=data(mp4)['streams']
 assert video['codec_name']=='h264' and video['avg_frame_rate']=='30/1',video
 v=cv2.VideoCapture(mp4)
 try:
  # Main toolbar, changed toolbar, then main canvas with its toolbar hidden.
  for color in [(255,135,62),(64,183,245),(255,34,34)]:
   for _ in range(4):
    ok,img=v.read()
    assert ok and img.shape==(256,256,3)
    rgb=img[16:-16,16:-16,::-1].astype(np.int16)
    assert np.abs(rgb-color).max()<32,(color,rgb.mean((0,1)))
  assert not v.read()[0]
 finally:
  v.release()
 print({'verifiedObserverFrames':12,'survivedBothStopOrders':True})
def check_sync():
 report=[inspect(tag) for tag in ('sync','sync-sw','sync60')]
 (folder/'measured.json').write_text(json.dumps(report,indent=2))
if __name__=='__main__':
 check_overlay()
 check_sync()
 check_capture_filter()
