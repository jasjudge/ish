// run <file> <first> <count> [v]: runs each instruction with several random states and prints hashes (or the states)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <signal.h>
#include <setjmp.h>
#include <sys/mman.h>
#ifdef __APPLE__
#include <pthread.h>
#include <libkern/OSCacheControl.h>
#endif
struct S{uint64_t x[31],nzcv;uint8_t v[32][16];uint64_t fpsr,sp;uint8_t mem[512];}__attribute__((aligned(64)));
static struct S in,out; static sigjmp_buf jb; static void h(int s){siglongjmp(jb,s);}
extern void tramp(struct S*in,struct S*out,void*code);
__asm__(
#ifdef __APPLE__
".globl _tramp\n.p2align 2\n_tramp:\n"
#else
".globl tramp\n.p2align 2\ntramp:\n"
#endif
"sub sp,sp,#192\n stp x19,x20,[sp]\n stp x21,x22,[sp,#16]\n stp x23,x24,[sp,#32]\n stp x25,x26,[sp,#48]\n stp x27,x28,[sp,#64]\n stp x29,x30,[sp,#80]\n stp d8,d9,[sp,#96]\n stp d10,d11,[sp,#112]\n stp d12,d13,[sp,#128]\n stp d14,d15,[sp,#144]\n stp x1,x2,[sp,#160]\n"
"mov x27,x0\n msr fpsr,xzr\n ldr x9,[x27,#776]\n msr fpcr,x9\n ldr x9,[x27,#248]\n msr nzcv,x9\n add x9,x27,#256\n"
"ldp q0,q1,[x9]\n ldp q2,q3,[x9,#32]\n ldp q4,q5,[x9,#64]\n ldp q6,q7,[x9,#96]\n ldp q8,q9,[x9,#128]\n ldp q10,q11,[x9,#160]\n ldp q12,q13,[x9,#192]\n ldp q14,q15,[x9,#224]\n ldp q16,q17,[x9,#256]\n ldp q18,q19,[x9,#288]\n ldp q20,q21,[x9,#320]\n ldp q22,q23,[x9,#352]\n ldp q24,q25,[x9,#384]\n ldp q26,q27,[x9,#416]\n ldp q28,q29,[x9,#448]\n ldp q30,q31,[x9,#480]\n"
// x30 is loaded by the generated code after the call address is in sp-relative storage: the code block itself jumps back through [sp,#176]
"adr x9,9f\n str x9,[sp,#176]\n ldp x0,x1,[x27]\n ldp x2,x3,[x27,#16]\n ldp x4,x5,[x27,#32]\n ldp x6,x7,[x27,#48]\n ldp x8,x9,[x27,#64]\n ldp x10,x11,[x27,#80]\n ldp x12,x13,[x27,#96]\n ldp x14,x15,[x27,#112]\n ldp x16,x17,[x27,#128]\n ldp x19,x20,[x27,#152]\n ldp x21,x22,[x27,#168]\n ldp x23,x24,[x27,#184]\n ldp x25,x26,[x27,#200]\n ldp x28,x29,[x27,#224]\n ldr x30,[x27,#240]\n ldr x27,[sp,#168]\n br x27\n"
"9: ldr x27,[sp,#160]\n stp x0,x1,[x27]\n stp x2,x3,[x27,#16]\n stp x4,x5,[x27,#32]\n stp x6,x7,[x27,#48]\n stp x8,x9,[x27,#64]\n stp x10,x11,[x27,#80]\n stp x12,x13,[x27,#96]\n stp x14,x15,[x27,#112]\n stp x16,x17,[x27,#128]\n stp x19,x20,[x27,#152]\n stp x21,x22,[x27,#168]\n stp x23,x24,[x27,#184]\n stp x25,x26,[x27,#200]\n stp x28,x29,[x27,#224]\n str x30,[x27,#240]\n mrs x9,nzcv\n str x9,[x27,#248]\n mrs x10,fpsr\n msr fpcr,xzr\n add x9,x27,#256\n str x10,[x9,#512]\n"
"stp q0,q1,[x9]\n stp q2,q3,[x9,#32]\n stp q4,q5,[x9,#64]\n stp q6,q7,[x9,#96]\n stp q8,q9,[x9,#128]\n stp q10,q11,[x9,#160]\n stp q12,q13,[x9,#192]\n stp q14,q15,[x9,#224]\n stp q16,q17,[x9,#256]\n stp q18,q19,[x9,#288]\n stp q20,q21,[x9,#320]\n stp q22,q23,[x9,#352]\n stp q24,q25,[x9,#384]\n stp q26,q27,[x9,#416]\n stp q28,q29,[x9,#448]\n stp q30,q31,[x9,#480]\n"
"ldp x19,x20,[sp]\n ldp x21,x22,[sp,#16]\n ldp x23,x24,[sp,#32]\n ldp x25,x26,[sp,#48]\n ldp x27,x28,[sp,#64]\n ldp x29,x30,[sp,#80]\n ldp d8,d9,[sp,#96]\n ldp d10,d11,[sp,#112]\n ldp d12,d13,[sp,#128]\n ldp d14,d15,[sp,#144]\n add sp,sp,#192\n ret\n");
static uint8_t*buf;static int mem,N=1,FP;static uint64_t rs; static uint64_t R(void){rs^=rs<<13;rs^=rs>>7;rs^=rs<<17;return rs*0x2545F4914F6CDD1Dull;}
static const double D[]={0,-0.0,1,-1,.5,1.5,2.5,-2.5,1e10,9.2233720368547758e18,-9.3e18,4294967295.5,2147483647.5,-2147483648.5,1e300,1e-310,3.14159,__builtin_inf(),-__builtin_inf(),__builtin_nan(""),0.1,65535.7};
static const uint64_t I[]={0,1,~0ull,0x8000000000000000ull,0x7fffffffffffffffull,0xffffffffull,0x80000000ull,0x7fffffffull,0x8000800080008000ull,0x7f807f807f807f80ull,0x00ff00ff00ff00ffull,63,64,31,32,0x7ff0000000000001ull,0x7f8000017fc00000ull};
static void fill(int k){for(int i=0;i<31;i++)in.x[i]=(R()&3)?R():I[R()%17];if(k%3==1)for(int i=0;i<31;i++)in.x[i]=I[R()%17];in.nzcv=(R()&15)<<28;in.sp=FP?(R()&3)<<22|(R()&7?0:(R()&3)<<24):0;
 for(int i=0;i<32;i++)for(int h=0;h<2;h++){uint64_t q;switch((k+(R()%5==0))%5){case 0:q=R();break;case 1:{double d=D[R()%22];memcpy(&q,&d,8);break;}case 2:{float f[2]={D[R()%22],D[R()%22]};memcpy(&q,f,8);break;}case 3:q=I[R()%17];break;default:{float f[2]={(int32_t)R()/65536.f,(int32_t)R()/1e9f};if(R()&1)memcpy(&q,f,8);else{double d=(int64_t)R()/4294967296.0;memcpy(&q,&d,8);}}}memcpy(in.v[i]+8*h,&q,8);}}

int main(int c,char**v){FILE*f=fopen(v[1],"rb");long a=atol(v[2]),n=atol(v[3]);int vb=c>4&&v[4][0]==118;mem=strstr(v[1],"mem")||strstr(v[1],"seq");if(strstr(v[1],"seq"))N=8;FP=strstr(v[1],"fp")!=0;fseek(f,a*4*N,0);uint32_t*w0=malloc(n*4*N);n=fread(w0,4*N,n,f);
#ifdef __APPLE__
 uint32_t*p=mmap(0,16384,PROT_READ|PROT_WRITE|PROT_EXEC,MAP_PRIVATE|MAP_ANON|MAP_JIT,-1,0);
#else
 uint32_t*p=mmap(0,16384,7,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
#endif
 if(mem)buf=mmap(0,65536*2,3,MAP_PRIVATE|MAP_ANON,-1,0);struct sigaction sa;memset(&sa,0,sizeof sa);sa.sa_handler=h;sa.sa_flags=SA_NODEFER|SA_ONSTACK;static char as[65536];stack_t ss={.ss_sp=as,.ss_size=sizeof as};sigaltstack(&ss,0);sigaction(SIGILL,&sa,0);sigaction(SIGSEGV,&sa,0);sigaction(SIGBUS,&sa,0);sigaction(SIGTRAP,&sa,0);sigaction(SIGFPE,&sa,0);
 for(long i=0;i<n;i++){uint32_t*w=w0+i*N-i;
#ifdef __APPLE__
  pthread_jit_write_protect_np(0);
#endif
  memcpy(p,w0+i*N,4*N);p[N]=0xf9405bfb;p[N+1]=0xd61f0360;
#ifdef __APPLE__
  pthread_jit_write_protect_np(1);sys_icache_invalidate(p,64);
#else
  __builtin___clear_cache((char*)p,(char*)(p+16));
#endif
  if(mem)memset(buf,0x5a,65536*2);
  uint64_t hs=0;int sg=0;for(int k=0;k<15&&!sg;k++){rs=(w[i]*1000003ull)^(k*7919ull+1);R();fill(k);memset(&out,0,sizeof out);uint64_t base=0;if(mem){for(int j=0;j<16384;j++)buf[65536-8192+j]=(j*37+k*11)^(j>>7);base=(uint64_t)buf+65536+(int64_t[]){0,16,-64,-8,4096-16,4096-24,8,64}[R()&7];int at=N==1&&((w[i]>>24&0x3f)==8)||N==1&&((w[i]&0x3f200c00)==0x38200000)||N>1;if(at)base&=~15ull;else if(k>=10)base+=(int64_t[]){1,2,4,8}[R()&3];in.x[28]=base;for(int j=0;j<31;j++)if(j!=27&&j!=28){int64_t o=(int64_t)(R()&0xff)-128;int ro=(w[i]&0x3b200c00)==0x38200800;if((at||(N>1&&j<9))&&j!=28){in.x[j]=(R()&3)?R():I[R()%17];continue;}in.x[j]=(!ro||(w[i]>>13&7)!=2)&&(R()&1)?(uint64_t)o:(uint32_t)(R()&0x7f);}}sg=sigsetjmp(jb,0);if(!sg)tramp(&in,&out,p);
   if(!sg){uint64_t q=out.fpsr;out.fpsr=0;if(FP)hs=hs*31+(q&0x9f);if(mem){out.x[28]-=base;uint64_t mh=0;for(int j=0;j<65536*2;j+=8){mh=(mh^*(uint64_t*)(buf+j))*0x9e3779b97f4a7c15ull;mh^=mh>>31;}out.fpsr=mh;hs=(hs^mh)*0x9e3779b97f4a7c15ull;}uint64_t*o=(void*)&out;for(int j=0;j<32+64;j++)hs=(hs^o[j])*0x9e3779b97f4a7c15ull,hs^=hs>>29;(void)q;
    if(vb){printf("%d mem %016llx off %d nzcv %llx->%llx",k,(long long)out.fpsr,(int)(base-(uint64_t)buf-65536),(long long)in.nzcv>>28,(long long)out.nzcv>>28);for(int j=0;j<31;j++)if(j!=18&&j!=27)printf(" x%d=%llx>%llx",j,(long long)in.x[j],(long long)out.x[j]);for(int j=0;j<32;j++){uint64_t*a=(void*)in.v[j],*b=(void*)out.v[j];printf(" v%d=%016llx%016llx>%016llx%016llx",j,(long long)a[1],(long long)a[0],(long long)b[1],(long long)b[0]);}printf("\n");}}}
  if(!vb)printf("%ld %d %016llx\n",a+i,sg,(long long)hs);fflush(stdout);}
}
