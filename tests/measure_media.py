"""Validate the exported media, not the event model. FFmpeg is a test reader only."""
from pathlib import Path
import cv2, json, numpy as np, subprocess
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
def check_sync():
 report=[inspect(tag) for tag in ('sync','sync-sw','sync60')]
 (folder/'measured.json').write_text(json.dumps(report,indent=2))
if __name__=='__main__':
 check_overlay()
 check_sync()
 check_capture_filter()
