# gen.py <out> <attrs> <seed> <millions> <per form>: choose instructions, evenly from every form
import random,subprocess,sys,re,collections,os
out,attrs,seed,mil,per=sys.argv[1],sys.argv[2],int(sys.argv[3]),float(sys.argv[4]),int(sys.argv[5]); random.seed(seed)
MC='/opt/homebrew/opt/llvm/bin/llvm-mc'
forms=collections.defaultdict(list)
MEM = os.environ.get('MEM')
def word():
    if MEM:
        r=random.getrandbits(32); r=(r&~(5<<25))|(4<<25); return (r&~(31<<5))|(28<<5)
    r=random.getrandbits(32); c=random.random()
    if c<.12: op=random.choice((8,9))            # data processing, immediate
    elif c<.32: op=random.choice((5,13))         # data processing, register
    else: op=random.choice((7,15))               # simd and fp
    r=(r&~(15<<25))|op<<25
    if op in(7,15) and random.random()<.75: r=(r&~(1<<31))&~(1<<28 if random.random()<.3 else 0)
    return r
N=int(mil*1e6); seen=set()
for chunk in range(0,N,250000):
    ws=[w for w in (word() for _ in range(250000)) if w not in seen]
    inp='\n'.join(' '.join(f'0x{w>>(8*k)&255:02x}' for k in range(4)) for w in ws)
    p=subprocess.run([MC,'-disassemble','-triple=aarch64','-mattr='+attrs,'--show-encoding'],input=inp,capture_output=True,text=True)
    for l in p.stdout.splitlines():
        m=re.match(r'\t(\S+)\s*(.*?)\s*// encoding: \[(.*)\]',l)
        if not m: continue
        b=[int(x,16) for x in m[3].split(',')]; w=b[0]|b[1]<<8|b[2]<<16|b[3]<<24; ops=m[2]
        if re.search(r'\b[xw](18|27)\b|\bw?sp\b',ops) or (MEM and not re.search(r'\[x28',ops)) or (MEM and re.search(r'\[x28, [xw]28',ops)) or (MEM and (re.match(r'(ldr|prfm|ldrsw)\s+\S+ #',l.strip()) or re.search(r'\b[xw]28\b',ops.split('[')[0]) or re.search(r'\][^!]*\b[xw]28\b',ops))) or m[1] in('adr','adrp','hint','mrs','msr','brk','hlt','svc'): continue
        key=m[1]+' '+re.sub(r'#-?[0-9a-fx.]+','#',re.sub(r'\b([a-z])\d+\b',r'\1',re.sub(r'\[\d+\]','[i]',ops.replace('xzr','x0').replace('wzr','w0'))))
        key=re.sub(r'\b(eq|ne|hs|lo|mi|pl|vs|vc|hi|ls|ge|lt|gt|le|al|nv)$','cc',key)
        if len(forms[key])<per: forms[key].append((w,m[1]+' '+ops)); seen.add(w)
L=[(w,t,k) for k in sorted(forms) for w,t in forms[k]]
open(out+'.txt','w').write(''.join(f'{w:08x}\t{t}\t{k}\n' for w,t,k in L)); import struct; open(out+'.bin','wb').write(b''.join(struct.pack('<I',w) for w,_,_ in L))
print(len(forms),'forms,',len(L),'instructions')
