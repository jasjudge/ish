# seq.py <out> <seed> <count>: sequences of 8 instructions that use each other's results
import random,sys,struct,re,subprocess
out,seed,n=sys.argv[1],int(sys.argv[2]),int(sys.argv[3]); random.seed(seed)
A=[l.rstrip('\n').split('\t') for l in open('big.txt')]; M=[l.rstrip('\n').split('\t') for l in open('mem.txt')]; bad={i for i,l in enumerate(open('mem.ref')) if l.split()[1]!='0'}
I=[int(w,16) for w,t,k in A if (int(w,16)>>25&7) in(4,5,0) or (int(w,16)>>26&7)==4]; V=[int(w,16) for w,t,k in A if (int(w,16)>>25&7)==7]
Mw=[int(w,16) for i,(w,t,k) in enumerate(M) if i not in bad and not re.match(r'(st|ld)l?a?x|cas|swp|prfm|clrex',t) and not re.search(r'\[x28, [xw]',t)]
g=lambda:random.choice([0,1,2,3,4,5,6,7])
def common():
    sf=random.getrandbits(1)<<31; d,a,b=g(),g(),g(); c=random.randrange(15); i=random.choice([0,1,2,7,8,255,4095,random.randrange(4096)]); r=random.randrange(12)
    return [lambda:0x11000000|sf|i<<10|a<<5|d,lambda:0x51000000|sf|i<<10|a<<5|d,lambda:0x71000000|sf|i<<10|a<<5|31,lambda:0x6b000000|sf|b<<16|a<<5|31,lambda:0x0b000000|sf|b<<16|a<<5|d,lambda:0x2b000000|sf|b<<16|a<<5|d,lambda:0x6b000000|sf|b<<16|a<<5|d,lambda:0x6a000000|sf|b<<16|a<<5|random.choice([31,d]),lambda:0x1a800000|sf|b<<16|c<<12|random.getrandbits(1)<<10|a<<5|d,lambda:0x1a9f07e0|sf|(c&14|1 if 0 else c^1)<<12|d,lambda:0x2a0003e0|sf|b<<16|d,lambda:0x52800000|sf|random.getrandbits(16)<<5|d][r]()
def lock(w):
    o=w>>25&15
    if o in(8,9): return (w&~31&~(31<<5))|g()|g()<<5 if (w>>23&7) not in(0,1,5) else (w&~31)|g()
    if o in(5,13):
        w=(w&~31&~(31<<5))|g()|g()<<5
        return w if (w>>21&0x3ff)==0x2d2 or (w>>21&0x3ff)==0x1d2 or (w>>21&0x7ff)&0x7ff==0x6d6 else (w&~(31<<16))|g()<<16
    return w
S=[]
for _ in range(n):
    q=[]; 
    for p in range(8):
        r=random.random(); left=8-p
        if r<.2 and left>1:
            o=random.randrange(1,left+1); k=random.random(); sf=random.getrandbits(1)<<31
            q.append(0x54000000|o<<5|random.randrange(14) if k<.5 else 0x34000000|sf|random.getrandbits(1)<<24|o<<5|g() if k<.8 else 0x36000000|random.getrandbits(1)<<24|random.getrandbits(5)<<19|random.getrandbits(1)<<31|o<<5|g())
        elif r<.6: q.append(common())
        elif r<.72: q.append(lock(random.choice(I)))
        elif r<.88:
            w=random.choice(Mw); q.append(w)
        else: q.append(random.choice(V))
    S.append(q)
# drop anything that doesn't decode, or touches registers the test needs
t='\n'.join(' '.join(f'0x{w>>(8*k)&255:02x}' for k in range(4)) for q in S for w in q)
p=subprocess.run(['/opt/homebrew/opt/llvm/bin/llvm-mc','-disassemble','-triple=aarch64','-mattr=+v8a,+neon,+aes,+lse,+crc','--show-encoding'],input=t,capture_output=True,text=True)
D={}
for l in p.stdout.splitlines():
    m=re.match(r'\t(.*?)\s*// encoding: \[(.*)\]',l)
    if m: b=[int(x,16) for x in m[2].split(',')]; D[b[0]|b[1]<<8|b[2]<<16|b[3]<<24]=m[1].replace('\t',' ')
ok=[q for q in S if all(w in D and not re.search(r'\b[xw](18|27)\b|\bw?sp\b',D[w]) and not re.match(r'\S+ [xw]28\b',D[w]) and not re.search(r'(^|\s)(ld|st)[a-z0-9]* [^\[]*\b[xw]28\b',D[w]) for w in q)]
open(out+'.bin','wb').write(b''.join(struct.pack('<8I',*q) for q in ok)); open(out+'.txt','w').write(''.join(f'{q[0]:08x}\t{" ; ".join(D[w] for w in q)}\tseq{i}\n' for i,q in enumerate(ok))); print(len(ok),'of',n,'sequences')
