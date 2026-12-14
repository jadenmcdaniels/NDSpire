#!/usr/bin/env python3
"""Where the ARM9's pc-relative literals lie (cpu4, measurement only): for every executed literal load of a bench run
with ` jitmap=MAP` in a build WITHOUT literal folding (litfold=0, or a tree before it), the literal's address against
the block that loads it: on the page of the block's start, of its end, on the next page, before the block, further;
its distance from the block's start; the host words its address took.
  python3 tools/cpu/jit_litstat.py RUN MAP [RUN MAP ...]
A literal load is a call of stub9_ld32 whose address in r0 is a constant (mov r0, #..; orr r0, r0, #..)."""
import sys, os, collections
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'speed'))
import speed_report as sr
def imm(w):
    r=(w>>8)&15; v=w&255
    return ((v>>(2*r))|(v<<(32-2*r)))&0xFFFFFFFF if r else v
def one(run, mp):
    sr.use_engine(run); rws, per_pc = sr.read_model(run+'/model.out'); frames=len(rws['frames'])
    exe=collections.Counter()
    for pc,n,c in per_pc: exe[pc]+=n
    syms=sr.read_symbols(run+'/symbols.txt'); lo=next(a for a,n in syms if n=='jit9_code')
    ld32=next(a for a,n in syms if n=='stub9_ld32' and lo-0x2000<=a<lo)
    tot=0; cls=collections.Counter(); dist=collections.Counter(); st=collections.Counter(); words=collections.Counter(); vals=collections.Counter()
    for l in open(mp):
        p=l.split()
        if not p: continue
        if p[0]=='b': cur=(int(p[1]),int(p[2],16),int(p[4],16),int(p[5]),[int(t[1:],16) for t in p[6:] if t[0]=='s'])
        elif p[0]=='w' and cur[0]==0:
            P,key,recs,sites=cur[1],cur[2],cur[3],cur[4]; w=[int(t,16) for t in p[1:]]
            pc=key&~1; isz=2 if key&1 else 4; end=pc+recs*isz
            for s in sites:
                k=s//4-1
                if k<1 or (w[k]&0x0F000000)!=0x0B000000: continue
                off=w[k]&0xFFFFFF
                if off&0x800000: off-=0x1000000
                if ((P+4*k+8+4*off)&0xFFFFFFFF)!=ld32: continue
                # constant chain into r0
                j=k-1; v=None; n=0
                while j>=0:
                    x=w[j]
                    if (x&0x0FF0F000)==0x03800000 and ((x>>16)&15)==0: n+=1; j-=1; continue   # orr r0,r0,#
                    if (x&0x0FFFF000)==0x03A00000: n+=1; v=j; break                               # mov r0,#
                    if (x&0x0FFFF000)==0x03E00000: n+=1; v=-2; break
                    break
                if v is None or v==-2: continue
                A=0
                for q in range(v,k): A|=imm(w[q])
                x=exe.get(P+4*k,0); tot+=x
                pg=lambda a:a>>12
                c='same page as block start' if pg(A)==pg(pc) else 'page of block end' if pg(A)==pg(end-1) else 'next page after end' if pg(A)==pg(end-1)+1 else 'before block' if A<pc else 'further'
                cls[c]+=x; st[c]+=1
                d=A-pc
                dist['<256B' if 0<=d<256 else '<1K' if 0<=d<1024 else '<4K' if 0<=d<4096 else '<0' if d<0 else '>=4K']+=x
                words[n]+=x
    print(run, 'literal loads a frame %.0f'%(tot/frames))
    for c,x in cls.most_common(): print('   %-26s %6.1f%%  (%d sites)'%(c,100.0*x/max(tot,1),st[c]))
    print('   distance from block start:', ', '.join('%s %.1f%%'%(k,100.0*v/max(tot,1)) for k,v in dist.most_common()))
    print('   address words:', ', '.join('%d: %.1f%%'%(k,100.0*v/max(tot,1)) for k,v in sorted(words.items())))
a=sys.argv[1:]
for i in range(0,len(a),2): one(a[i],a[i+1])
