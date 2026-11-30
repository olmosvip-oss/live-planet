# shapes a stacked choir toward the reference's tone, room and level. usage: shape.py out.wav [ref.wav]
import sys, numpy as np, soundfile as sf
from scipy.signal import fftconvolve, firwin2
sr=48000; dry=np.load('dry.npy'); L=len(dry)
ref,_=sf.read(sys.argv[2] if len(sys.argv)>2 else 'iac.wav'); off=int(0.18*sr)
dry=np.concatenate([np.zeros((off,2)),dry])[:len(ref)]; L=len(ref)
def ltas(x):
  m=x.mean(1); f,P=None,0
  N=8192
  for i in range(0,len(m)-N,N//2): P=P+np.abs(np.fft.rfft(m[i:i+N]*np.hanning(N)))**2
  return P
# room first (its tone counts too): a short, dense stereo room, decorrelated left and right
rt=1.1; t=np.arange(int(rt*sr))/sr; rng=np.random.default_rng(3)
ir=np.stack([rng.standard_normal(len(t)),rng.standard_normal(len(t))],1)*np.exp(-6.9*t/rt)[:,None]
ir[:int(0.02*sr)]=0; ir/=np.sqrt((ir**2).sum(0))
wet=np.stack([fftconvolve(dry[:,0]+dry[:,1],ir[:,c])[:L] for c in (0,1)],1)*0.5
mix=dry+wet*float(sys.argv[3] if len(sys.argv)>3 else 0.35)
# tone: match the reference's long-term spectrum (1/3-octave smooth, held to +-12 dB)
f=np.fft.rfftfreq(8192,1/sr); A,B=ltas(mix),ltas(ref)
g=np.sqrt(B/(A+1e-12))
cent=np.geomspace(40,20000,90); gs=[]
for c in cent:
  m=(f>c/1.12)&(f<c*1.12); gs.append(np.median(g[m]) if m.any() else 1)
gs=np.array(gs); gs/=np.exp(np.mean(np.log(gs[(cent>300)&(cent<3000)])))
gs=np.clip(gs,10**(-8/20),10**(8/20))
fq=np.concatenate([[0],cent,[sr/2]])/(sr/2); gg=np.concatenate([[gs[0]],gs,[gs[-1]]])
h=firwin2(2047,fq,gg); mix=np.stack([fftconvolve(mix[:,c],h,'same') for c in (0,1)],1)
np.save('eq.npy',np.stack([cent,20*np.log10(gs)]))
# level: the reference's loudness, peaks held under with a soft knee
r=np.sqrt((ref**2).mean())/np.sqrt((mix**2).mean()); mix*=r
ax=np.abs(mix); k=ax>0.6; mix[k]=np.sign(mix[k])*(0.6+0.37*np.tanh((ax[k]-0.6)/0.37))
sf.write(sys.argv[1],mix,sr,subtype='PCM_24')
for nm,z in [('ref',ref),('ours',mix)]:
  m=z.mean(1); wd=np.sqrt(((z[:,0]-z[:,1])**2).mean())/np.sqrt(((z[:,0]+z[:,1])**2).mean())
  S=np.abs(np.fft.rfft(m*np.hanning(len(m)))); fr=np.fft.rfftfreq(len(m),1/sr); tot=(S**2).sum()
  b=[10*np.log10((S[(fr>=a)&(fr<c)]**2).sum()/tot) for a,c in [(60,200),(200,500),(500,1500),(1500,4000),(4000,9000),(9000,20000)]]
  print('%-5s rms %.1f width %.2f bands %s'%(nm,20*np.log10(np.sqrt((m**2).mean())),wd,' '.join('%.1f'%v for v in b)))
print('eq dB at', ' '.join('%d:%+.0f'%(c,v) for c,v in zip(cent[::8],20*np.log10(gs[::8]))))
