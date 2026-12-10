#include "ptrace.h"
#include "kernel/calls.h"
#include "kernel/errno.h"
#include "kernel/signal.h"
#include "task.h"
#include <string.h>

#define AUDIT_ARCH_AARCH64_ 0xc00000b7

// A tracee that ended while its tracer can't see it through the usual
// wait for a child (a thread, or a process started by another tracee).
// Kept in the tracer's ptrace_exits list until the tracer waits for it.
struct ptrace_exit {
    pid_t_ pid;
    uid_t_ uid;
    int status;
    struct list link;
};

// Is task traced by the process that current belongs to? pids_lock held.
static bool traced_by_current(struct task *task) {
    return task->ptrace.traced && task->ptrace.tracer != NULL &&
        task->ptrace.tracer->group == current->group;
}

static void ptrace_link(struct task *task, struct task *tracer) {
    task->ptrace.tracer = tracer;
    task->ptrace.traced = true;
    list_add_tail(&tracer->tracees, &task->ptrace.tracee_link);
}

void ptrace_unlink(struct task *task) {
    if (task->ptrace.tracer != NULL)
        list_remove(&task->ptrace.tracee_link);
    task->ptrace.tracer = NULL;
    task->ptrace.traced = false;
    task->ptrace.syscall_stops = false;
    task->ptrace.options = 0;
}

// Returns the stopped tracee with the given pid, locked with its ptrace lock
static struct task *find_tracee(pid_t_ pid) {
    lock(&pids_lock);
    struct task *task = pid_get_task(pid);
    if (task == NULL || !traced_by_current(task)) {
        unlock(&pids_lock);
        return NULL;
    }
    lock(&task->ptrace.lock);
    unlock(&pids_lock);
    if (!task->ptrace.stopped) {
        unlock(&task->ptrace.lock);
        return NULL;
    }
    return task;
}

static void resume(struct task *task, int sig) {
    task->ptrace.resume_signal = sig;
    task->ptrace.stopped = false;
    task->ptrace.signal = 0;
    notify(&task->ptrace.cond);
}

static bool sigkill_pending(void) {
    if (current->sighand == NULL)
        return false;
    lock(&current->sighand->lock);
    bool killed = sigset_has(current->pending, SIGKILL_);
    unlock(&current->sighand->lock);
    return killed;
}

int ptrace_stop(int status, int kind, struct siginfo_ *info) {
    // strace -c works out the time spent in each call from this
    struct rusage_ rusage = rusage_get_current();
    lock(&current->group->lock);
    rusage_add(&rusage, &current->group->rusage);
    unlock(&current->group->lock);

    lock(&pids_lock);
    struct task *tracer = current->ptrace.tracer;
    if (!current->ptrace.traced || tracer == NULL || sigkill_pending()) {
        unlock(&pids_lock);
        return 0;
    }
    lock(&current->ptrace.lock);
    current->ptrace.stopped = true;
    current->ptrace.signal = status;
    current->ptrace.stop_kind = kind;
    current->ptrace.resume_signal = 0;
    current->ptrace.rusage = rusage;
    if (info != NULL)
        current->ptrace.info = *info;
    else
        current->ptrace.info = (struct siginfo_) {
            .sig = SIGTRAP_,
            .code = status,
            .kill.pid = current->pid,
            .kill.uid = current->uid,
        };
    unlock(&current->ptrace.lock);
    notify(&tracer->group->child_exit);
    send_signal(tracer, SIGCHLD_, (struct siginfo_) {
        .code = CLD_TRAPPED_,
        .child.pid = current->pid,
        .child.uid = current->uid,
        .child.status = status & 0xff,
    });
    unlock(&pids_lock);

    lock(&current->ptrace.lock);
    int sig = 0;
    while (current->ptrace.stopped) {
        // The timeout is only a fallback: a SIGKILL or the tracer resuming us
        // notifies the cond
        struct timespec timeout = {.tv_sec = 1};
        wait_for_ignore_signals(&current->ptrace.cond, &current->ptrace.lock, &timeout);
        if (sigkill_pending()) {
            current->ptrace.stopped = false;
            current->ptrace.signal = 0;
            sig = -1;
            break;
        }
    }
    if (sig == 0)
        sig = current->ptrace.resume_signal;
    current->ptrace.resume_signal = 0;
    unlock(&current->ptrace.lock);
    return sig;
}

int ptrace_syscall_enter(int nr) {
    current->ptrace.syscall_nr = nr;
    int status = SIGTRAP_;
    if (current->ptrace.options & PTRACE_O_TRACESYSGOOD_)
        status |= 0x80;
    if (ptrace_stop(status, PTRACE_STOP_SYSCALL_ENTRY, NULL) < 0)
        do_exit_group(SIGKILL_);
    return current->ptrace.syscall_nr;
}

void ptrace_syscall_exit(void) {
    if (!current->ptrace.traced || !current->ptrace.syscall_stops)
        return;
    int status = SIGTRAP_;
    if (current->ptrace.options & PTRACE_O_TRACESYSGOOD_)
        status |= 0x80;
    if (ptrace_stop(status, PTRACE_STOP_SYSCALL_EXIT, NULL) < 0)
        do_exit_group(SIGKILL_);
}

void ptrace_event(int event, qword_t message) {
    if (!current->ptrace.traced || !(current->ptrace.options & (1 << event)))
        return;
    if (event == PTRACE_EVENT_EXIT_) {
        if (current->ptrace.exit_reported)
            return;
        current->ptrace.exit_reported = true;
    }
    current->ptrace.message = message;
    // Being killed here is handled by the caller's next check for signals.
    // The exit event must not exit again.
    ptrace_stop(SIGTRAP_ | event << 8, PTRACE_STOP_EVENT, NULL);
}

int ptrace_clone_event(struct task *child, int event) {
    if (!current->ptrace.traced || !(current->ptrace.options & (1 << event)))
        return 0;

    lock(&pids_lock);
    if (current->ptrace.tracer != NULL) {
        ptrace_link(child, current->ptrace.tracer);
        child->ptrace.options = current->ptrace.options;
        // Linux starts a followed task with a SIGSTOP
        send_signal(child, SIGSTOP_, (struct siginfo_) {.code = SI_USER_});
    } else {
        event = 0;
    }
    unlock(&pids_lock);
    return event;
}

void ptrace_exit(struct task *task) {
    struct task *tracer = task->ptrace.tracer;
    if (tracer != NULL) {
        // The tracer of its own child process sees the exit when it waits for
        // the child. Any other tracer gets a record of it.
        bool child = task == task->group->leader && task->parent != NULL &&
            task->parent->group == tracer->group;
        if (!child) {
            struct ptrace_exit *record = malloc(sizeof(*record));
            if (record != NULL) {
                *record = (struct ptrace_exit) {
                    .pid = task->pid,
                    .uid = task->uid,
                    .status = task->exit_code,
                };
                list_add_tail(&tracer->ptrace_exits, &record->link);
            }
            notify(&tracer->group->child_exit);
        }
        ptrace_unlink(task);
    }

    // Let go of the tasks this one traces
    struct task *tracee, *tmp;
    list_for_each_entry_safe(&task->tracees, tracee, tmp, ptrace.tracee_link) {
        bool kill = tracee->ptrace.options & PTRACE_O_EXITKILL_;
        ptrace_unlink(tracee);
        if (kill)
            send_signal(tracee, SIGKILL_, SIGINFO_NIL);
        lock(&tracee->ptrace.lock);
        if (tracee->ptrace.stopped)
            resume(tracee, 0);
        unlock(&tracee->ptrace.lock);
    }
    struct ptrace_exit *record, *record_tmp;
    list_for_each_entry_safe(&task->ptrace_exits, record, record_tmp, link) {
        list_remove(&record->link);
        free(record);
    }
}

// Used by do_wait, with pids_lock held. Finds a stop or an exit of a task
// traced by current that the usual wait for a child doesn't cover.
bool ptrace_wait_other(pid_t_ pid, struct siginfo_ *info, struct rusage_ *rusage, bool exited, bool nowait, bool *found) {
    struct task *thread;
    list_for_each_entry(&current->group->threads, thread, group_links) {
        struct ptrace_exit *record, *tmp;
        list_for_each_entry_safe(&thread->ptrace_exits, record, tmp, link) {
            if (pid != -1 && record->pid != pid)
                continue;
            *found = true;
            if (!exited)
                continue;
            info->child.pid = record->pid;
            info->child.uid = record->uid;
            info->child.status = record->status;
            if (rusage != NULL)
                *rusage = (struct rusage_) {};
            if (!nowait) {
                list_remove(&record->link);
                free(record);
            }
            return true;
        }
        struct task *tracee;
        list_for_each_entry(&thread->tracees, tracee, ptrace.tracee_link) {
            if (pid != -1 && tracee->pid != pid)
                continue;
            // Child processes are handled by the usual wait
            if (tracee == tracee->group->leader && tracee->parent != NULL &&
                    tracee->parent->group == current->group)
                continue;
            *found = true;
            lock(&tracee->ptrace.lock);
            if (tracee->ptrace.stopped && tracee->ptrace.signal) {
                info->child.pid = tracee->pid;
                info->child.uid = tracee->uid;
                info->child.status = tracee->ptrace.signal << 8 | 0x7f;
                if (rusage != NULL)
                    *rusage = tracee->ptrace.rusage;
                if (!nowait)
                    tracee->ptrace.signal = 0;
                unlock(&tracee->ptrace.lock);
                return true;
            }
            unlock(&tracee->ptrace.lock);
        }
    }
    return false;
}

static int get_regset(struct task *task, addr_t type, addr_t iov_addr, bool set) {
    struct iovec_ iov;
    if (user_get(iov_addr, iov))
        return _EFAULT;
    struct cpu_state *cpu = &task->cpu;
    union {
        struct user_pt_regs_ regs;
        struct user_fpsimd_state_ fp;
        qword_t tls;
        int_t nr;
    } buf = {};
    size_t size;
    switch (type) {
        case NT_PRSTATUS_:
            size = sizeof(buf.regs);
            memcpy(buf.regs.regs, cpu->regs, sizeof(cpu->regs));
            buf.regs.sp = cpu->sp;
            buf.regs.pc = cpu->pc;
            buf.regs.pstate = cpu->nzcv;
            break;
        case NT_PRFPREG_:
            size = sizeof(buf.fp);
            memcpy(buf.fp.vregs, cpu->fp, sizeof(buf.fp.vregs));
            buf.fp.fpsr = cpu->fpsr;
            buf.fp.fpcr = cpu->fpcr;
            break;
        case NT_ARM_TLS_:
            size = sizeof(buf.tls);
            buf.tls = cpu->tls_ptr;
            break;
        case NT_ARM_SYSTEM_CALL_:
            size = sizeof(buf.nr);
            buf.nr = task->ptrace.syscall_nr;
            break;
        default:
            return _EINVAL;
    }
    if (iov.len < size)
        size = iov.len;

    if (!set) {
        if (user_write(iov.base, &buf, size))
            return _EFAULT;
    } else {
        if (user_read(iov.base, &buf, size))
            return _EFAULT;
        switch (type) {
            case NT_PRSTATUS_:
                memcpy(cpu->regs, buf.regs.regs, sizeof(cpu->regs));
                cpu->sp = buf.regs.sp;
                cpu->pc = buf.regs.pc;
                arm64_set_nzcv(cpu, buf.regs.pstate & 0xf0000000);
                break;
            case NT_PRFPREG_:
                memcpy(cpu->fp, buf.fp.vregs, sizeof(buf.fp.vregs));
                cpu->fpsr = buf.fp.fpsr;
                cpu->fpcr = buf.fp.fpcr;
                break;
            case NT_ARM_TLS_:
                cpu->tls_ptr = buf.tls;
                break;
            case NT_ARM_SYSTEM_CALL_:
                task->ptrace.syscall_nr = buf.nr;
                break;
        }
    }
    iov.len = size;
    if (user_put(iov_addr, iov))
        return _EFAULT;
    return 0;
}

static int get_syscall_info(struct task *task, addr_t size, addr_t addr) {
    struct cpu_state *cpu = &task->cpu;
    struct ptrace_syscall_info_ info = {
        .arch = AUDIT_ARCH_AARCH64_,
        .instruction_pointer = cpu->pc,
        .stack_pointer = cpu->sp,
    };
    size_t actual = offsetof(struct ptrace_syscall_info_, entry);
    switch (task->ptrace.stop_kind) {
        case PTRACE_STOP_SYSCALL_ENTRY:
            info.op = 1;
            info.entry.nr = task->ptrace.syscall_nr;
            for (int i = 0; i < 6; i++)
                info.entry.args[i] = cpu->regs[i];
            actual = offsetof(struct ptrace_syscall_info_, entry.args) + sizeof(info.entry.args);
            break;
        case PTRACE_STOP_SYSCALL_EXIT:
            info.op = 2;
            info.exit.rval = (sqword_t) cpu->regs[0];
            info.exit.is_error = info.exit.rval < 0 && info.exit.rval >= -4095;
            actual = offsetof(struct ptrace_syscall_info_, exit.is_error) + 1;
            break;
    }
    if (size > actual)
        size = actual;
    if (user_write(addr, &info, size))
        return _EFAULT;
    return actual;
}

static int attach(pid_t_ pid) {
    lock(&pids_lock);
    struct task *task = pid_get_task(pid);
    int err = _ESRCH;
    if (task == NULL)
        goto out;
    err = _EPERM;
    if (task->group == current->group || task->ptrace.traced)
        goto out;
    if (!superuser() && (current->uid != task->uid || current->uid != task->suid || task->undumpable))
        goto out;
    ptrace_link(task, current);
    send_signal(task, SIGSTOP_, (struct siginfo_) {
        .code = SI_USER_,
        .kill.pid = current->pid,
        .kill.uid = current->uid,
    });
    err = 0;
out:
    unlock(&pids_lock);
    return err;
}

dword_t sys_ptrace(dword_t request, dword_t pid, addr_t addr, addr_t data) {
    STRACE("ptrace(%#x, %d, %#llx, %#llx)", request, pid, (unsigned long long) addr, (unsigned long long) data);

    switch (request) {
        case PTRACE_TRACEME_:
            lock(&pids_lock);
            if (current->ptrace.traced || current->parent == NULL) {
                unlock(&pids_lock);
                return _EPERM;
            }
            ptrace_link(current, current->parent);
            unlock(&pids_lock);
            return 0;

        case PTRACE_ATTACH_:
            return attach(pid);

        // Not supported. strace checks for these and does without them.
        case PTRACE_SEIZE_:
        case PTRACE_INTERRUPT_:
        case PTRACE_LISTEN_:
        // ARM64 has no hardware single step in this emulator
        case PTRACE_SINGLESTEP_:
            return _EIO;
    }

    struct task *child = find_tracee(pid);
    if (!child)
        return _ESRCH;
    int err = 0;

    switch (request) {
        case PTRACE_PEEKTEXT_:
        case PTRACE_PEEKDATA_: {
            qword_t peek;
            if (user_get_task(child, addr, peek) || user_put(data, peek))
                err = _EFAULT;
            break;
        }

        case PTRACE_POKETEXT_:
        case PTRACE_POKEDATA_:
            if (user_write_task_ptrace(child, addr, &data, sizeof(data)))
                err = _EFAULT;
            break;

        case PTRACE_CONT_:
        case PTRACE_SYSCALL_:
            if (data >= NUM_SIGS) {
                err = _EIO;
                break;
            }
            child->ptrace.syscall_stops = request == PTRACE_SYSCALL_;
            resume(child, data);
            break;

        case PTRACE_KILL_:
            unlock(&child->ptrace.lock);
            lock(&pids_lock);
            send_signal(child, SIGKILL_, SIGINFO_NIL);
            unlock(&pids_lock);
            lock(&child->ptrace.lock);
            if (child->ptrace.stopped)
                resume(child, 0);
            break;

        case PTRACE_DETACH_:
            if (data >= NUM_SIGS) {
                err = _EIO;
                break;
            }
            unlock(&child->ptrace.lock);
            lock(&pids_lock);
            ptrace_unlink(child);
            unlock(&pids_lock);
            lock(&child->ptrace.lock);
            resume(child, data);
            break;

        case PTRACE_SETOPTIONS_:
            if (data & ~PTRACE_O_SUPPORTED_) {
                err = _EINVAL;
                break;
            }
            child->ptrace.options = data;
            break;

        case PTRACE_GETEVENTMSG_:
            if (user_put(data, child->ptrace.message))
                err = _EFAULT;
            break;

        case PTRACE_GETSIGINFO_: {
            // Linux's siginfo is 128 bytes
            char buf[128] = {};
            memcpy(buf, &child->ptrace.info, sizeof(child->ptrace.info) < sizeof(buf) ? sizeof(child->ptrace.info) : sizeof(buf));
            if (user_write(data, buf, sizeof(buf)))
                err = _EFAULT;
            break;
        }

        case PTRACE_SETSIGINFO_:
            if (user_get(data, child->ptrace.info))
                err = _EFAULT;
            break;

        case PTRACE_GETREGSET_:
        case PTRACE_SETREGSET_:
            err = get_regset(child, addr, data, request == PTRACE_SETREGSET_);
            break;

        case PTRACE_GET_SYSCALL_INFO_:
            err = get_syscall_info(child, addr, data);
            break;

        default:
            // Includes PEEKUSER, POKEUSER and GETREGS, which ARM64 Linux
            // doesn't have either
            err = _EIO;
            break;
    }
    unlock(&child->ptrace.lock);
    return err;
}
