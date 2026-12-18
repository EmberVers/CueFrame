"""Build an offline, redistributable acceptance scene from generated media."""
from io import BytesIO
from pathlib import Path
from PIL import Image, ImageDraw
import json
import math
import numpy as np
import subprocess
import zipfile


def stage(rgb):
    y,x=np.mgrid[0:360,0:640]
    light=np.exp(-((x-320)**2+(y-174)**2)/78000)
    rgb=np.asarray(rgb)
    floor=np.maximum(0,y-289) / 72
    data=(np.array([14,18,25])+light[...,None]*rgb*.15+
          (y>288)[...,None]*(1-floor[...,None])*rgb*.12)
    im=Image.fromarray(data.astype(np.uint8))
    g=ImageDraw.Draw(im)
    g.line((0,289,640,289),fill=tuple((rgb*.4).astype(int)))
    for i in range(0,641,40):
        g.line((i,289,i*1.55-176,360),fill=tuple((rgb*.18).astype(int)))
    for j in (297,308,324,346):
        g.line((0,j,640,j),fill=tuple((rgb*.19).astype(int)))
    return im


def position(t):
    for start,stop,apex in ((0,42,199),(42,71,94),(71,90,43),(90,96,4)):
        if t<=stop:
            p=(t-start)/(stop-start)
            return 57+5.5*t,261-4*p*(1-p)*apex,apex
    raise ValueError(t)


def draw(stage,accent,t):
    im=stage.copy()
    g=ImageDraw.Draw(im)
    def ink(v):
        return tuple(int(c*v) for c in accent)
    for j in range(0,96,2):
        x,y,_=position(j)
        size=1 if j>t else 2
        g.ellipse((x-size,y-size,x+size,y+size),fill=ink(.38 if j>t else .68))
    x,y,h=position(t)
    for i in range(9,0,-1):
        if t<=i*1.5:
            continue
        a,b,_=position(t-i*1.5)
        r=(10-i)*1.55
        g.ellipse((a-r,b-r,a+r,b+r),fill=ink(.67-i*.049))
    squash=max(0,1-min(abs(t-k) for k in [0,42,71,90,96])/3.5)
    ry=28-10*squash;rx=28*28/ry
    y=min(y+10*squash,289-ry)
    shadow=27+15*math.exp(-abs(261-y)/25)
    g.ellipse((x-shadow,285,x+shadow,296),fill=(12,15,21))
    g.ellipse((x-rx,y-ry,x+rx,y+ry),fill=ink(.9))
    for i in range(28,0,-1):
        r=i/28
        point=x-rx*.25*(1-r),y-ry*.37*(1-r)
        color=tuple(min(255,int(c*(1.05-r*.2)+(1-r)*95)) for c in accent)
        g.ellipse((point[0]-rx*r,point[1]-ry*r,point[0]+rx*r,point[1]+ry*r),fill=color)
    g.arc((x-rx*.87,y-ry*.87,x+rx*.87,y+ry*.87),204,259,fill='#fffdfa',width=3)
    return im


def create(out: Path):
    a,b=(61,201,184),(240,139,59)
    s1,s2=stage(a),stage(b)
    frames=[draw(s1,a,i) for i in range(96)]
    gif=[draw(s2,b,i) for i in range(0,96,2)]
    path=out/'scene.mp4'
    subprocess.run(['ffmpeg','-v','error','-f','rawvideo','-pix_fmt','rgb24','-s','640x360','-r','24',
                    '-i','-','-an','-c:v','libx264','-preset','fast','-crf','17','-threads','2',
                    '-movflags','faststart','-pix_fmt','yuv420p','-y',str(path)],
                   check=True,input=b''.join(im.tobytes() for im in frames),creationflags=subprocess.CREATE_NO_WINDOW)
    with zipfile.ZipFile(out/'scene.frameref','w') as z:
        nodes=[]
        def add(kind, x,y,w,h,**more):
            nodes.append(dict(type=kind,id=f'key{len(nodes)}',x=x,y=y,w=w,h=h,**more))
        def media(name,im):
            buf=BytesIO()
            im.save(buf,format='PNG')
            z.writestr('media/'+name,buf.getvalue())
        z.write(path,'media/arc.mp4')
        buf=BytesIO()
        gif[0].save(buf,format='GIF',save_all=True,append_images=gif[1:],duration=[80,80,90]*16,loop=0)
        z.writestr('media/arc.gif',buf.getvalue())
        add('region',0,0,920,340,text='01    弹跳节奏',opacity=12,color='#5085C9')
        add('media',18,50,432,243,name='弹跳.mp4',key='media/arc.mp4',frame=27,loop=True,
            tag='原速',color='#56C6B6',**{'in':24,'out':65})
        add('media',470,50,432,243,name='慢动作.gif',key='media/arc.gif',frame=27,loop=True,
            tag='半速',color='#F69A53',speed=.5)
        add('note',944,0,212,222,text='节奏观察\n\n第一次触地后，球的高度降到一半。\n\n对比下落和回弹时的形变。',color='#F4C65E')
        add('region',0,368,1156,239,text='02    关键姿势',opacity=11,color='#54CEAA')
        for i,(j,tag) in enumerate(((21,'腾空'),(38,'下落'),(42,'触地'),(51,'回弹'))):
            im=frames[j]
            name=f'pose{j}.png'
            media(name,im)
            add('media',17+i*285,418,266,149.625,name=tag+'.png',key='media/'+name,tag=tag,color='#81D8C6')
        z.writestr('board.json',json.dumps(dict(cueframe=dict(v=1,nodes=nodes)),ensure_ascii=False).encode('utf8'))
    path.unlink()
