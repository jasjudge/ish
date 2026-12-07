# Attaches to iSH on a device and prepares executable memory for it when it asks.
# usage: python3 jit-helper.py <device udid> <pid>
import subprocess,sys,time
sys.path.insert(0,subprocess.run(['xcrun','lldb','-P'],capture_output=True,text=True).stdout.strip())
import lldb
udid,pid=sys.argv[1],sys.argv[2]
d=lldb.SBDebugger.Create(); d.SetAsync(True); ci=d.GetCommandInterpreter()
def run(c):
    r=lldb.SBCommandReturnObject(); ci.HandleCommand(c,r); print('>',c,'|',(r.GetOutput() or '').strip()[:200],(r.GetError() or '').strip()[:400],flush=True); return r.Succeeded()
run(f'device select {udid}'); run(f'device process attach --pid {pid}')
L=d.GetListener()
def wait_stop(t):
    """wait for the process to stop, returns its state"""
    ev=lldb.SBEvent(); end=time.time()+t
    while time.time()<end:
        if not L.WaitForEvent(1,ev) or not lldb.SBProcess.EventIsProcessEvent(ev): continue
        st=lldb.SBProcess.GetStateFromEvent(ev)
        if st==lldb.eStateStopped and lldb.SBProcess.GetRestartedFromEvent(ev): continue
        if st in (lldb.eStateStopped,lldb.eStateExited,lldb.eStateCrashed,lldb.eStateDetached): return st
    return None
s=wait_stop(90); p=d.GetSelectedTarget().GetProcess(); print('attached, state',s,'threads',p.GetNumThreads(),flush=True)
for g in ('SIGUSR1','SIGPIPE'): run(f'process handle {g} -n false -p true -s false')
PAGE=16384; idle=0
e=p.Continue(); print('continue',e,flush=True)
while True:
    s=wait_stop(120)
    if s!=lldb.eStateStopped: print('state',s); break
    th=None; e=lldb.SBError(); info=[]
    for t in p:
        pc=t.GetFrameAtIndex(0).GetPC(); insn=p.ReadUnsignedFromMemory(pc,4,e); info.append((t.GetStopReason(),t.GetStopDescription(80),hex(pc)))
        if insn==(0xd4200000|0xf00d<<5): th=t; break
    if th is None:
        idle+=1; print('stopped without a request:',[x for x in info if x[0] not in (0,1)][:3] or info[:2],flush=True)
        if idle>6: run('bt 8'); break
        p.Continue(); continue
    idle=0; p.SetSelectedThread(th); f=th.GetFrameAtIndex(0); pc=f.GetPC()
    reg=lambda n:f.FindRegister(n).GetValueAsUnsigned()
    op,x0,x1=reg('x16'),reg('x0'),reg('x1'); print(f'request {op} x0={x0:#x} x1={x1:#x}',flush=True)
    f.SetPC(pc+4)
    if op==0:
        p.Detach(); print('detached',flush=True); break
    t=time.time()
    if x0==0:
        x0=p.AllocateMemory(x1,lldb.ePermissionsReadable|lldb.ePermissionsExecutable,e); print('allocated',hex(x0),e,flush=True)
    # Every page has to be written to by the debugger. Big writes get split into
    # as few packets as possible, which is a lot faster than one at a time.
    CHUNK=1<<20
    for o in range(0,x1,CHUNK):
        p.WriteMemory(x0+o,bytes(min(CHUNK,x1-o)),e)
        if not e.Success(): print('write failed',hex(x0+o),e,flush=True); break
    print(f'prepared {x1>>20} MB in {time.time()-t:.1f} s',flush=True)
    f=th.GetFrameAtIndex(0); f.FindRegister('x0').SetValueFromCString(hex(x0),e); print('set x0',e,flush=True); p.Continue()
