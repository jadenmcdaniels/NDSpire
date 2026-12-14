#!/usr/bin/env python3
"""The ARM9 arena's state-block traffic by guest register (cpu4, measurement only): the executed `ldr rX, [r11, #4g]` /
`str rX, [r11, #4g]` of the unpinned guest registers a frame, their share of the arena's executed instructions and of
the words on its missed lines: what pinning one of them could take out of the translated code.
  python3 tools/cpu/jit_regstat.py RUN MAP [RUN MAP ...]      (RUN: a bench run with ` jitmap=MAP`)"""
import sys, os, collections
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'speed'))
import speed_report as sr
def one(run, mp):
    sr.use_engine(run); rws, per_pc = sr.read_model(run+'/model.out'); frames=len(rws['frames'])
    exe=collections.Counter(); cyc=collections.Counter()
    for pc,n,c in per_pc: exe[pc]+=n; cyc[pc]+=c
    miss=collections.Counter()
    for l in open(run+'/model.out.misses'):
        p=l.split()
        if len(p)>=3 and p[0]!='pc': miss[int(p[0],16)>>5]+=int(p[1])
    tot=0; ld=collections.Counter(); st=collections.Counter(); lw=collections.Counter(); fetched=0; totw=0
    for l in open(mp):
        p=l.split()
        if not p: continue
        if p[0]=='b': cur=(int(p[1]),int(p[2],16))
        elif p[0]=='w' and cur[0]==0:
            P=cur[1]; w=[int(t,16) for t in p[1:]]
            for k,x in enumerate(w):
                a=P+4*k; n=exe.get(a,0); tot+=n
                m=miss.get(a>>5,0); totw+=m
                if (x&0x0FFF0000)==0x059B0000 and (x&0xFFF)<64:
                    g=(x&0xFFF)>>2; ld[g]+=n; lw[g]+=m
                elif (x&0x0FFF0000)==0x058B0000 and (x&0xFFF)<64:
                    g=(x&0xFFF)>>2; st[g]+=n; lw[g]+=m
    print('%s: ARM9 arena %.0f instructions a frame; state-block ldr / str of guest registers, executed a frame (share), and their share of the words on missed lines'%(run, tot/frames))
    for g in sorted(set(ld)|set(st), key=lambda g:-(ld[g]+st[g])):
        print('   r%-2d ldr %7.0f  str %6.0f  = %4.1f%% of the instructions, %4.1f%% of missed-line words'%(g, ld[g]/frames, st[g]/frames, 100.0*(ld[g]+st[g])/max(tot,1), 100.0*lw[g]/max(totw,1)))
a=sys.argv[1:]
for i in range(0,len(a),2): one(a[i],a[i+1])
