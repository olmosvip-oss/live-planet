# a choir from AI-sung takes, each its own singer in its own place: tone pulled back to its recording, placed
# across the whole stereo (not just left and right), at its own level. Writes dry.npy (for shape.py) and solo/*.wav
import sys, os, numpy as np, soundfile as sf
from scipy.signal import resample_poly, fftconvolve, firwin2
sr=48000; L=int(14.5*sr); R='/Users/user/Music/Loopwright/My Voices/'
#        voice           pan    dB
# pan: -1 full left, 0 center, 1 full right. A spread of 20/30/50/70/100% so the choir fills the whole stereo
PLACE=[('Normal',           0.0,  0.0), ('Normal 2',         0.2, -1.0), ('Full',            -0.2, -1.0),
       ('Nasal',           -0.3,  0.0), ('Nasal 2',          0.3, -1.0),
       ('Tunnel',           0.5,  0.0), ('Tunnel 2',        -0.5, -1.0),
       ('Head',             0.7, -2.0), ('Head 2',          -0.7, -3.0),
       ('Falsetto',        -1.0, -2.0), ('Falsetto 2',       1.0, -3.0),
       ('High Chipmunk',    0.3, -3.0), ('High Chipmunk 2', -0.5, -4.0),
       ('Low',             -0.2,  0.0), ('Low 2',            0.5,  0.0),
       ('Low Tunnel',       0.2,  0.0), ('Low Tunnel 2',    -0.3,  0.0),
       ('Low Nasal',        0.3,  0.0), ('Low Nasal 2',     -0.7,  0.0),
       ('Kid',             -0.7, -2.0), ('Kid 2',            1.0, -3.0),
       ('Kid same notes',   0.7, -2.0), ('Kid same notes 2',-1.0, -3.0)]
def rec(n):
  n=n[:-2] if n.endswith(' 2') else n
  return n.replace(' same notes','')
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
  r,rs=sf.read(R+rec(name)+'.wav'); r=r.mean(1) if r.ndim>1 else r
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
