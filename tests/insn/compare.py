# compare.py <shellix> <fakefs with gcc> <set>: run in the guest (restarting after crashes) and compare
import subprocess,os,sys,collections
B,FS,S=sys.argv[1:4]; G=[B,'-f',FS]
def g(c,inp=None,t=600): return subprocess.run(G+['/bin/sh','-c','export PATH=/usr/bin:/bin; '+c],input=inp,capture_output=True,timeout=t)
r=g('mkdir -p /root/t; cat > /root/t/run.c; gcc -O1 -w -o /root/t/run /root/t/run.c',open('run.c','rb').read()); 
if r.returncode: print(r.stderr.decode()[-500:]); sys.exit(1)
g(f'cat > /root/t/{S}.bin',open(S+'.bin','rb').read())
T=[l.rstrip('\n').split('\t') for l in open(S+'.txt')]; ref=[l.split() for l in open(S+'.ref')]
for _ in range(3):
    for k,l in enumerate(subprocess.run(['./run-mac',S+'.bin','0','10000000'],capture_output=True,text=True).stdout.splitlines()):
        if l.split()!=ref[k]: ref[k][1]='99'
got={}; i=0; crash=[]
import threading,queue,time
while i<len(ref):
    p=subprocess.Popen(G+['/root/t/run',f'/root/t/{S}.bin',str(i),'100000'],stdout=subprocess.PIPE,stderr=subprocess.DEVNULL); q=queue.Queue()
    def rd(p=p,q=q):
        for l in p.stdout: q.put(l)
        q.put(None)
    threading.Thread(target=rd,daemon=True).start(); n=i
    while True:
        try: l=q.get(timeout=4)
        except queue.Empty: break
        if l is None: break
        l=l.decode().split()
        if len(l)==3: got[int(l[0])]=(l[1],l[2]); n=int(l[0])+1
    p.kill(); p.wait()
    if n<len(ref): crash.append(n); got[n]=('crash','')
    i=n+1
    if len(crash)>400: print('too many crashes, stopped at',i); break
for k in range(len(ref)): got.setdefault(k,('crash',''))
bad=collections.defaultdict(lambda:[0,0,0,0,None])
for k,(a,s,h) in enumerate(ref):
    b=bad[T[k][2]]; b[0]+=1; gs,gh=got[k]
    if s!='0': continue
    if gs!='0': b[1]+= gs!='crash'; b[3]+=gs=='crash'; b[4]=b[4] or k
    elif gh!=h: b[2]+=1; b[4]=b[4] or k
u={k:v for k,v in bad.items() if v[1]}; w={k:v for k,v in bad.items() if v[2] }; c={k:v for k,v in bad.items() if v[3]}
print(f'{len(bad)} forms: {len(u)} unsupported, {len(w)} wrong, {len(c)} crash the engine')
open(S+'.bad','w').write(''.join(f'{"U" if v[1] else ""}{"W" if v[2] else ""}{"C" if v[3] else ""}\t{v[0]}\t{v[1]}/{v[2]}/{v[3]}\t{v[4]}\t{T[v[4]][0]}\t{T[v[4]][1]}\t{k}\n' for k,v in bad.items() if v[4] is not None))
for n,x in(('UNSUPPORTED',u),('WRONG',w),('CRASH',c)):
    m=collections.Counter(k.split()[0] for k in x); print(n+':',', '.join(f'{a}({b})' if b>1 else a for a,b in sorted(m.items())))
