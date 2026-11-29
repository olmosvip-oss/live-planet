# a choir from AI-sung takes, each its own singer in its own place: tone pulled back to its recording, placed
# across the whole stereo (not just left and right), at its own level. Writes dry.npy (for shape.py) and solo/*.wav
import sys, os, numpy as np, soundfile as sf
from scipy.signal import resample_poly, fftconvolve, firwin2
sr=48000; L=int(14.5*sr); R='/Users/user/Music/Loopwright/My Voices/'
#        voice           pan    dB
PLACE=[('Normal',        0.0,  0.0), ('Nasal',  -0.55, 0.0), ('Tunnel', 0.55, 0.0), ('Falsetto', -0.9, -2.0),
       ('Head',          0.9, -2.0), ('High Chipmunk', 0.3, -3.0), ('Low', -0.25, 0.0), ('Low Tunnel', 0.25, 0.0), ('Kid', -0.3, -2.0), ('Kid same notes', 0.15, -2.0)]
def ltas(y,s,N=4096):
  P=0
  for i in range(0,len(y)-N,N//2):
    w=y[i:i+N]
    if np.sqrt((w*w).mean())>0.01: P=P+np.abs(np.fft.rfft(w*np.hanning(N)))**2
  return np.fft.rfftfreq(N,1/s),P
os.makedirs('solo',exist_ok=True); out=np.zeros((L,2))
for name,pan,db in PLACE:
  p='vc3/%s.wav'%name
  if not os.path.exists(p): continue
  y,s=sf.read(p); y=y.mean(1) if y.ndim>1 else y
  r,rs=sf.read(R+name.replace(' same notes','')+'.wav'); r=r.mean(1) if r.ndim>1 else r
  if rs!=s: r=resample_poly(r,s,rs)
  f,A=ltas(y,s); _,B=ltas(r,s)
  c=np.geomspace(80,s/2*0.95,48); g=[]
  for x in c:
    m=(f>x/1.12)&(f<x*1.12); g.append(np.sqrt(B[m].mean()/(A[m].mean()+1e-12)) if m.any() else 1)
  g=np.array(g); g/=np.exp(np.log(g[(c>300)&(c<3000)]).mean()); g=np.clip(g,10**(-12/20),10**(12/20))
  h=firwin2(1023,np.concatenate([[0],c,[s/2]])/(s/2),np.concatenate([[g[0]],g,[g[-1]]])); y=fftconvolve(y,h,'same')
  if s!=sr: y=resample_poly(y,sr,s)
  y=np.pad(y,(0,max(0,L-len(y))))[:L]; y=y/(np.sqrt((y**2).mean())+1e-9)*10**(db/20)*0.1
  sf.write('solo/%s.wav'%name,y,sr,subtype='PCM_24')
  a=(pan+1)*np.pi/4; out[:,0]+=y*np.cos(a)*1.414; out[:,1]+=y*np.sin(a)*1.414
np.save('dry.npy',out)
