#include "kernel/calls.h"
#include "kernel/signal.h"
#include "fs/fd.h"
#include "fs/poll.h"

// signalfd(2): reading from it receives signals that the process has blocked.

static struct fd_ops signalfd_ops;

// So that delivering a signal can wake up whoever is waiting for it
static struct list signalfds = LIST_INITIALIZER(signalfds);
static lock_t signalfds_lock = LOCK_INITIALIZER;
static atomic_int signalfd_count = 0;

struct signalfd_siginfo_ {
    uint32_t signo;
    int32_t sig_errno;
    int32_t code;
    uint32_t pid;
    uint32_t uid;
    int32_t fd;
    uint32_t tid;
    uint32_t band;
    uint32_t overrun;
    uint32_t trapno;
    int32_t status;
    int32_t value_int;
    uint64_t value_ptr;
    uint64_t utime;
    uint64_t stime;
    uint64_t addr;
    uint8_t pad[48];
};
static_assert(sizeof(struct signalfd_siginfo_) == 128, "signalfd_siginfo size");

fd_t sys_signalfd4(fd_t f, addr_t mask_addr, dword_t mask_size, int_t flags) {
    STRACE("signalfd4(%d, %#x, %d, %#x)", f, mask_addr, mask_size, flags);
    if (flags & ~(O_CLOEXEC_|O_NONBLOCK_))
        return _EINVAL;
    sigset_t_ mask;
    int err = user_get_sigset(mask_addr, mask_size, &mask);
    if (err)
        return err;
    sigset_del(&mask, SIGKILL_);
    sigset_del(&mask, SIGSTOP_);

    if (f != -1) {
        struct fd *fd = f_get(f);
        if (fd == NULL)
            return _EBADF;
        if (fd->ops != &signalfd_ops)
            return _EINVAL;
        atomic_store(&fd->signalfd.mask, mask);
        // There might be something to read now
        notify(&fd->cond);
        poll_wakeup(fd, POLL_READ);
        return f;
    }

    struct fd *fd = adhoc_fd_create(&signalfd_ops);
    if (fd == NULL)
        return _ENOMEM;
    atomic_init(&fd->signalfd.mask, mask);
    atomic_init(&fd->signalfd.tgid, current->tgid);
    lock(&signalfds_lock);
    list_add(&signalfds, &fd->kernel_links);
    signalfd_count++;
    unlock(&signalfds_lock);
    return f_install(fd, flags);
}

// Signals for the whole process are queued on the group leader
static struct task *signalfd_find(sigset_t_ mask) {
    if (current->pending & mask)
        return current;
    struct task *leader = current->group->leader;
    if (leader != current && leader->sighand == current->sighand && leader->pending & mask)
        return leader;
    return NULL;
}

static ssize_t signalfd_read(struct fd *fd, void *buf, size_t bufsize) {
    struct signalfd_siginfo_ *out = buf;
    size_t max = bufsize / sizeof(*out);
    if (max == 0)
        return _EINVAL;

    size_t n = 0;
    atomic_store(&fd->signalfd.tgid, current->tgid);
    lock(&current->sighand->lock);
    while (n < max) {
        sigset_t_ mask = atomic_load(&fd->signalfd.mask);
        struct task *task = signalfd_find(mask);
        if (task == NULL) {
            if (n > 0)
                break;
            int err = _EAGAIN;
            if (!(fd->flags & O_NONBLOCK_))
                err = wait_for(&fd->cond, &current->sighand->lock, NULL);
            if (err < 0) {
                unlock(&current->sighand->lock);
                return err;
            }
            continue;
        }

        struct siginfo_ info;
        if (!signal_dequeue(task, mask, &info))
            continue;
        out[n] = (struct signalfd_siginfo_) {
            .signo = info.sig,
            .sig_errno = info.sig_errno,
            .code = info.code,
        };
        if (info.code == SI_TIMER_) {
            out[n].tid = info.timer.timer;
            out[n].overrun = info.timer.overrun;
            out[n].value_int = info.timer.value.sv_int;
            out[n].value_ptr = info.timer.value.sv_ptr;
        } else if (info.sig == SIGCHLD_) {
            out[n].pid = info.child.pid;
            out[n].uid = info.child.uid;
            out[n].status = info.child.status;
            out[n].utime = info.child.utime;
            out[n].stime = info.child.stime;
        } else if (info.sig == SIGSEGV_ || info.sig == SIGBUS_ || info.sig == SIGILL_ || info.sig == SIGFPE_ || info.sig == SIGTRAP_) {
            out[n].addr = info.fault.addr;
        } else {
            out[n].pid = info.kill.pid;
            out[n].uid = info.kill.uid;
            // SI_QUEUE and SI_MESGQ
            if (info.code == SI_QUEUE_ || info.code == -3) {
                out[n].value_int = info.queue.value.sv_int;
                out[n].value_ptr = info.queue.value.sv_ptr;
            }
        }
        n++;
    }
    unlock(&current->sighand->lock);
    return n * sizeof(*out);
}

static int signalfd_poll(struct fd *fd) {
    // This is called with the poll's lock, and signalfd_notify can be called with
    // pids_lock and then takes the poll's lock. So this can't take any locks, and it
    // doesn't need to, since there's always a wakeup after changing pending.
    atomic_store(&fd->signalfd.tgid, current->tgid);
    return signalfd_find(atomic_load(&fd->signalfd.mask)) != NULL ? POLL_READ : 0;
}

static int signalfd_close(struct fd *fd) {
    lock(&signalfds_lock);
    list_remove(&fd->kernel_links);
    signalfd_count--;
    unlock(&signalfds_lock);
    return 0;
}

// Must be called without any sighand's lock
void signalfd_notify(struct task *task, int sig) {
    if (atomic_load(&signalfd_count) == 0)
        return;
    lock(&signalfds_lock);
    struct fd *fd;
    list_for_each_entry(&signalfds, fd, kernel_links) {
        // There can be one in many processes, and this signal is only for one of them
        if (sigset_has(atomic_load(&fd->signalfd.mask), sig) && atomic_load(&fd->signalfd.tgid) == task->tgid) {
            notify(&fd->cond);
            poll_wakeup(fd, POLL_READ);
        }
    }
    unlock(&signalfds_lock);
}

static struct fd_ops signalfd_ops = {
    .read = signalfd_read,
    .poll = signalfd_poll,
    .close = signalfd_close,
};
