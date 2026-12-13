$ErrorActionPreference='Stop'
$dir=Join-Path (Split-Path $PSScriptRoot -Parent) 'build\Release\check'
New-Item -ItemType Directory -Force -Path $dir | Out-Null
$voice=New-Object -ComObject SAPI.SpVoice
$voice.Voice=$voice.GetVoices('Language=804').Item(0)
$voice.Rate=2
$code=(1..4 | ForEach-Object {Get-Random -Minimum 1 -Maximum 10}) -join '，'
$row=Get-Random -Minimum 0 -Maximum 3
$test=@{row=$row;code=($code -replace '，','')} | ConvertTo-Json
[System.IO.File]::WriteAllText((Join-Path $dir 'challenge.json'), $test)
$phrases=@('现在看这个移动的光点。','先停在这里。我圈的是这一行。','这句话只在暂停的时候播放。',"恢复。号码，$code。")
for($n=0;$n -lt $phrases.Count;$n++) {
  $stream=New-Object -ComObject SAPI.SpFileStream
  $stream.Open((Join-Path $dir "line$n.wav"),3,$false)
  try {$voice.AudioOutputStream=$stream; [void]$voice.Speak($phrases[$n],0)}finally{$stream.Close()}
}
@'
from pathlib import Path
import numpy as np, wave
d=Path('build/Release/check')
a=np.zeros(48000*16,dtype='<f4')
for n,start in enumerate([.20,3.15,7.1,10.28]):
 with wave.open(str(d/('line%d.wav'%n)),'rb') as sound:
  assert sound.getsampwidth()==2
  pcm=np.frombuffer(sound.readframes(sound.getnframes()),dtype='<i2').reshape(-1,sound.getnchannels()).mean(axis=1)
  p=np.interp(np.arange(0,len(pcm),sound.getframerate()/48000),np.arange(len(pcm)),pcm)
  p*=.043/np.max(np.abs(p))
  assert len(p)/48000<[2.6,3.8,2.9,5.4][n],(n,len(p))
  t=int(start*48000)
  a[t:t+len(p)]=p
for t in (2.88,6.85,14.48):
 i=int(t*48000)
 a[i:i+2400]=np.sin(np.arange(2400)*2*np.pi*930/48000)*0.08
a.tofile(d/'line.f32')
'@ | python -
if($LASTEXITCODE){throw 'Failed to prepare the audio fixture'}
