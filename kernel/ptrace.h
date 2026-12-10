#ifndef KERNEL_PTRACE_H
#define KERNEL_PTRACE_H

#include "misc.h"

#define PTRACE_TRACEME_ 0
#define PTRACE_PEEKTEXT_ 1
#define PTRACE_PEEKDATA_ 2
#define PTRACE_PEEKUSER_ 3
#define PTRACE_POKETEXT_ 4
#define PTRACE_POKEDATA_ 5
#define PTRACE_POKEUSER_ 6
#define PTRACE_CONT_ 7
#define PTRACE_KILL_ 8
#define PTRACE_SINGLESTEP_ 9
#define PTRACE_ATTACH_ 16
#define PTRACE_DETACH_ 17
#define PTRACE_SYSCALL_ 24
#define PTRACE_SETOPTIONS_ 0x4200
#define PTRACE_GETEVENTMSG_ 0x4201
#define PTRACE_GETSIGINFO_ 0x4202
#define PTRACE_SETSIGINFO_ 0x4203
#define PTRACE_GETREGSET_ 0x4204
#define PTRACE_SETREGSET_ 0x4205
#define PTRACE_SEIZE_ 0x4206
#define PTRACE_INTERRUPT_ 0x4207
#define PTRACE_LISTEN_ 0x4208
#define PTRACE_GET_SYSCALL_INFO_ 0x420e

#define PTRACE_O_TRACESYSGOOD_ 0x1
#define PTRACE_O_TRACEFORK_ 0x2
#define PTRACE_O_TRACEVFORK_ 0x4
#define PTRACE_O_TRACECLONE_ 0x8
#define PTRACE_O_TRACEEXEC_ 0x10
#define PTRACE_O_TRACEVFORKDONE_ 0x20
#define PTRACE_O_TRACEEXIT_ 0x40
#define PTRACE_O_EXITKILL_ 0x100000
#define PTRACE_O_SUPPORTED_ (0x7f | PTRACE_O_EXITKILL_)

#define PTRACE_EVENT_FORK_ 1
#define PTRACE_EVENT_VFORK_ 2
#define PTRACE_EVENT_CLONE_ 3
#define PTRACE_EVENT_EXEC_ 4
#define PTRACE_EVENT_VFORK_DONE_ 5
#define PTRACE_EVENT_EXIT_ 6

// What kind of stop a tracee is in, for PTRACE_GET_SYSCALL_INFO
#define PTRACE_STOP_SIGNAL 0
#define PTRACE_STOP_SYSCALL_ENTRY 1
#define PTRACE_STOP_SYSCALL_EXIT 2
#define PTRACE_STOP_EVENT 3

// Register sets for PTRACE_GETREGSET (ARM64)
#define NT_PRSTATUS_ 1
#define NT_PRFPREG_ 2
#define NT_ARM_TLS_ 0x401
#define NT_ARM_SYSTEM_CALL_ 0x404

struct user_pt_regs_ {
    qword_t regs[31];
    qword_t sp;
    qword_t pc;
    qword_t pstate;
};

struct user_fpsimd_state_ {
    qword_t vregs[64];
    dword_t fpsr;
    dword_t fpcr;
    dword_t reserved[2];
};

struct ptrace_syscall_info_ {
    byte_t op;
    byte_t pad[3];
    dword_t arch;
    qword_t instruction_pointer;
    qword_t stack_pointer;
    union {
        struct {
            qword_t nr;
            qword_t args[6];
        } entry;
        struct {
            sqword_t rval;
            byte_t is_error;
        } exit;
    };
};

struct task;
struct siginfo_;
dword_t sys_ptrace(dword_t request, dword_t pid, addr_t addr, addr_t data);

// Called by the tracee itself, with no locks held.
// Before and after a system call. The entry stop returns the system call
// number to run (the tracer can change it), or -1 to skip the call.
int ptrace_syscall_enter(int nr);
void ptrace_syscall_exit(void);
// A PTRACE_EVENT_* stop, if the tracer asked for that event
void ptrace_event(int event, qword_t message);
// Stops and waits for the tracer. Returns the signal the tracer passed when
// resuming, or -1 if the task was killed while stopped.
int ptrace_stop(int status, int kind, struct siginfo_ *info);
// A new task created by a traced task, if the tracer asked to follow it
// Returns the event, or 0 if the new task isn't followed.
int ptrace_clone_event(struct task *child, int event);
// The task is exiting: report it to the tracer and let go of its tracees.
// Called with pids_lock held.
void ptrace_exit(struct task *task);
// Stop tracing task. pids_lock held.
void ptrace_unlink(struct task *task);
// For wait: a stop or exit of a tracee that isn't a child process.
// pid is -1 for any. pids_lock held.
struct rusage_;
bool ptrace_wait_other(pid_t_ pid, struct siginfo_ *info, struct rusage_ *rusage, bool exited, bool nowait, bool *found);

#endif /* KERNEL_PTRACE_H */
