#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# weak_files.py: of $RADXA_WORK/rec/v20.cs8 a loop in the chip's own packing, clean, with noise to 8, 5 and 3 dB, and noise alone, into
# $RADXA_WORK/trial/*.bin: for a fpvNOW with trials/11 (FPVNOW_TRIAL names the file; another one put in its place is taken within a second).
import numpy as np, os
C=os.environ.get("RADXA_WORK",os.path.expanduser("~/.cache/radxa"))+"/"; os.makedirs(C+"trial",exist_ok=True); K=30976
a=np.fromfile(C+"rec/v20.cs8",np.int8).astype(np.float32); x=(a[0::2]+1j*a[1::2]).astype(np.complex64)
def dem(z): return np.angle(z[1:]*np.conj(z[:-1])).astype(np.float32)
# the loop: 36 frames (PAL's colour comes round every 4), by the recording itself
n0=36*800000; w=200000; s=200000
ref=dem(x[s:s+w]); ref-=ref.mean(); m=4000
t=dem(x[s+n0-m:s+n0+w+m]); t-=t.mean()
N=1<<int(np.ceil(np.log2(len(t)+len(ref)))); c=np.fft.irfft(np.fft.rfft(t,N)*np.conj(np.fft.rfft(ref,N)),N)[:2*m]
i=int(c.argmax()); L=(n0+i-m)//4*4; print("loop",L,"samples; off",i-m,"; peak %.2f"%(c[i]/(np.linalg.norm(ref)*np.linalg.norm(t[i:i+len(ref)]))))
x=x[s:s+L]; rms=np.sqrt((np.abs(x)**2).mean()/2); rng=np.random.default_rng(1); f=np.fft.fftfreq(1<<16,1/20e6)
def pack(z,name):
    z=z*(rms/np.sqrt((np.abs(z)**2).mean()/2))                       # the chip's gain control: as loud as before
    q=lambda v: np.clip(np.rint((v+120)/16),0,15).astype(np.uint8)
    I=q(z.real).reshape(-1,4); Q=q(z.imag).reshape(-1,4); o=np.empty_like(I)
    o[:,3]=I[:,0]<<4|I[:,2]; o[:,2]=I[:,1]<<4|I[:,3]; o[:,1]=Q[:,0]<<4|Q[:,2]; o[:,0]=Q[:,1]<<4|Q[:,3]
    o=o.ravel(); np.concatenate([o,o[:K]]).tofile(C+"trial/"+name); print(name,o.size)
P=(np.abs(x)**2).mean()
pack(x,"clean.bin")
for db in (8,5,3):
    g=np.sqrt(P/10**(db/10)/2); pack(x+(g*(rng.standard_normal(L,np.float32)+1j*rng.standard_normal(L,np.float32))).astype(np.complex64),"cn%d.bin"%db)
pack((rng.standard_normal(L,np.float32)+1j*rng.standard_normal(L,np.float32)).astype(np.complex64),"noise.bin")
