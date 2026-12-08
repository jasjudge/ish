#include <string.h>
#include <sys/stat.h>
#include "kernel/calls.h"
#include "kernel/fs.h"
#include "kernel/signal.h"
#include "fs/fd.h"
#include "fs/poll.h"
#include "util/timer.h"

// POSIX message queues

#define MQ_PRIO_MAX 32768
#define MQ_MAX_MESSAGES 65536
#define MQ_MAX_SIZE (16 << 20)
#define SIGEV_SIGNAL_ 0
#define SIGEV_NONE_ 1
#define SI_MESGQ_ -3

struct mq_attr_ {
    sqword_t flags, max_messages, message_size, count;
    sqword_t _reserved[4];
};

struct mq_message {
    struct list links;
    dword_t priority;
    size_t size;
    char data[];
};

struct mqueue {
    struct list links; // in queues, unless it's been unlinked
    char name[256];
    struct statbuf stat;
    bool unlinked;
    struct list fds;
    struct list messages; // highest priority first
    sqword_t max_messages, message_size, count;
    cond_t changed;
    int receivers;
    pid_t_ notify_pid; // 0 if there isn't one
    struct sigevent_ notify;
};

static struct list queues = LIST_INITIALIZER(queues);
// for everything here
static lock_t mq_lock = LOCK_INITIALIZER;
static struct fd_ops mqueue_ops;

static void mq_free_if_unused(struct mqueue *queue) {
    if (!queue->unlinked || !list_empty(&queue->fds))
        return;
    struct mq_message *message, *tmp;
    list_for_each_entry_safe(&queue->messages, message, tmp, links) {
        list_remove(&message->links);
        free(message);
    }
    cond_destroy(&queue->changed);
    free(queue);
}

static int mq_read_name(addr_t name_addr, char *name) {
    char raw[258];
    if (user_read_string(name_addr, raw, sizeof(raw)))
        return _EFAULT;
    if (strnlen(raw, sizeof(raw)) > 255)
        return _ENAMETOOLONG;
    if (raw[0] == '\0')
        return _ENOENT;
    if (strchr(raw, '/') != NULL || strcmp(raw, ".") == 0 || strcmp(raw, "..") == 0)
        return _EACCES;
    strcpy(name, raw);
    return 0;
}

static struct mqueue *mq_find(const char *name) {
    struct mqueue *queue;
    list_for_each_entry(&queues, queue, links)
        if (strcmp(queue->name, name) == 0)
            return queue;
    return NULL;
}

fd_t sys_mq_open(addr_t name_addr, int_t flags, dword_t mode, addr_t attr_addr) {
    char name[256];
    int err = mq_read_name(name_addr, name);
    if (err < 0)
        return err;
    STRACE("mq_open(\"%s\", %#x, %#o, %#llx)", name, flags, mode, (long long) attr_addr);
    struct mq_attr_ attr = {.max_messages = 10, .message_size = 8192};
    if (flags & O_CREAT_ && attr_addr != 0) {
        if (user_get(attr_addr, attr))
            return _EFAULT;
        if (attr.max_messages <= 0 || attr.max_messages > MQ_MAX_MESSAGES || attr.message_size <= 0 || attr.message_size > MQ_MAX_SIZE)
            return _EINVAL;
    }

    struct fd *fd = adhoc_fd_create(&mqueue_ops);
    if (fd == NULL)
        return _ENOMEM;
    lock(&mq_lock);
    struct mqueue *queue = mq_find(name);
    if (queue != NULL) {
        if (flags & O_CREAT_ && flags & O_EXCL_)
            err = _EEXIST;
        if (err == 0 && (flags & O_ACCMODE_) != O_WRONLY_)
            err = access_check(&queue->stat, AC_R);
        if (err == 0 && (flags & O_ACCMODE_) != O_RDONLY_)
            err = access_check(&queue->stat, AC_W);
    } else if (!(flags & O_CREAT_)) {
        err = _ENOENT;
    } else {
        queue = calloc(1, sizeof(*queue));
        if (queue == NULL) {
            err = _ENOMEM;
        } else {
            static ino_t next_inode = 1;
            lock(&current->fs->lock);
            mode &= ~current->fs->umask;
            unlock(&current->fs->lock);
            strcpy(queue->name, name);
            queue->stat = (struct statbuf) {.mode = S_IFREG | (mode & 0777), .uid = current->euid, .gid = current->egid, .nlink = 1, .inode = next_inode++};
            queue->max_messages = attr.max_messages;
            queue->message_size = attr.message_size;
            list_init(&queue->fds);
            list_init(&queue->messages);
            cond_init(&queue->changed);
            list_add(&queues, &queue->links);
        }
    }
    if (err == 0) {
        fd->mqueue.queue = queue;
        fd->mqueue.access = flags & O_ACCMODE_;
        fd->stat = queue->stat;
        fd->flags = flags & O_NONBLOCK_;
        list_add(&queue->fds, &fd->kernel_links);
    }
    unlock(&mq_lock);
    if (err < 0) {
        fd_close(fd);
        return err;
    }
    return f_install(fd, flags & (O_CLOEXEC_|O_NONBLOCK_));
}

int_t sys_mq_unlink(addr_t name_addr) {
    char name[256];
    int err = mq_read_name(name_addr, name);
    if (err < 0)
        return err;
    STRACE("mq_unlink(\"%s\")", name);
    lock(&mq_lock);
    struct mqueue *queue = mq_find(name);
    if (queue == NULL) {
        err = _ENOENT;
    } else if (!superuser() && current->euid != queue->stat.uid) {
        err = _EACCES;
    } else {
        list_remove(&queue->links);
        queue->unlinked = true;
        mq_free_if_unused(queue);
    }
    unlock(&mq_lock);
    return err;
}

static int mq_get(fd_t f, int not_access, struct fd **fd_out) {
    struct fd *fd = f_get_retained(f);
    if (fd == NULL)
        return _EBADF;
    if (fd->ops != &mqueue_ops || fd->mqueue.access == not_access) {
        fd_close(fd);
        return _EBADF;
    }
    *fd_out = fd;
    return 0;
}

static int mq_read_timeout(addr_t timeout_addr, struct timespec *timeout) {
    if (timeout_addr == 0)
        return 0;
    struct timespec_ user_timeout;
    if (user_get(timeout_addr, user_timeout))
        return _EFAULT;
    if (user_timeout.sec < 0 || user_timeout.nsec < 0 || user_timeout.nsec >= 1000000000)
        return _EINVAL;
    *timeout = (struct timespec) {.tv_sec = user_timeout.sec, .tv_nsec = user_timeout.nsec};
    return 0;
}

// Timeouts are when to stop waiting
static int mq_wait(struct fd *fd, struct timespec *end) {
    if (fd->flags & O_NONBLOCK_)
        return _EAGAIN;
    if (end == NULL)
        return wait_for(&fd->mqueue.queue->changed, &mq_lock, NULL);
    struct timespec left = timespec_subtract(*end, timespec_now(CLOCK_REALTIME));
    if (!timespec_positive(left))
        return _ETIMEDOUT;
    int err = wait_for(&fd->mqueue.queue->changed, &mq_lock, &left);
    return err == _ETIMEDOUT ? 0 : err; // check if there's something first
}

// Must be called without mq_lock, since polling can happen with the poll's lock
static void mq_wakeup_polls(struct mqueue *queue) {
    struct fd *fds[64];
    int count = 0;
    lock(&mq_lock);
    struct fd *fd;
    list_for_each_entry(&queue->fds, fd, kernel_links)
        if (count < 64)
            fds[count++] = fd_retain(fd);
    unlock(&mq_lock);
    for (int i = 0; i < count; i++) {
        poll_wakeup(fds[i], POLL_READ | POLL_WRITE);
        fd_close(fds[i]);
    }
}

int_t sys_mq_timedsend(fd_t f, addr_t msg_addr, qword_t size, dword_t priority, addr_t timeout_addr) {
    STRACE("mq_timedsend(%d, %#llx, %lld, %d, %#llx)", f, (long long) msg_addr, (long long) size, priority, (long long) timeout_addr);
    if (priority >= MQ_PRIO_MAX)
        return _EINVAL;
    struct timespec timeout;
    int err = mq_read_timeout(timeout_addr, &timeout);
    if (err < 0)
        return err;
    struct fd *fd;
    err = mq_get(f, O_RDONLY_, &fd);
    if (err < 0)
        return err;
    struct mqueue *queue = fd->mqueue.queue;
    struct mq_message *message = NULL;
    if (size > (qword_t) queue->message_size) {
        err = _EMSGSIZE;
        goto out;
    }
    message = malloc(sizeof(*message) + size);
    err = _ENOMEM;
    if (message == NULL)
        goto out;
    message->priority = priority;
    message->size = size;
    err = _EFAULT;
    if (user_read(msg_addr, message->data, size))
        goto out;

    lock(&mq_lock);
    err = 0;
    while (queue->count >= queue->max_messages && err == 0)
        err = mq_wait(fd, timeout_addr != 0 ? &timeout : NULL);
    pid_t_ notify_pid = 0;
    struct sigevent_ event;
    if (err == 0) {
        struct mq_message *before;
        bool added = false;
        list_for_each_entry(&queue->messages, before, links) {
            if (before->priority < priority) {
                list_add_before(&before->links, &message->links);
                added = true;
                break;
            }
        }
        if (!added)
            list_add_tail(&queue->messages, &message->links);
        message = NULL;
        // This is only for when it was empty and nobody was waiting, and only once
        if (queue->count++ == 0 && queue->receivers == 0) {
            notify_pid = queue->notify_pid;
            event = queue->notify;
            queue->notify_pid = 0;
        }
        notify(&queue->changed);
    }
    unlock(&mq_lock);
    if (err == 0)
        mq_wakeup_polls(queue);
    if (notify_pid != 0 && event.method == SIGEV_SIGNAL_) {
        lock(&pids_lock);
        struct task *task = pid_get_task(notify_pid);
        if (task != NULL) {
            struct siginfo_ info = {.code = SI_MESGQ_, .queue = {.pid = current->tgid, .uid = current->uid, .value = event.value}};
            send_signal(task, event.signo, info);
        }
        unlock(&pids_lock);
    }
out:
    free(message);
    fd_close(fd);
    return err;
}

int_t sys_mq_timedreceive(fd_t f, addr_t msg_addr, qword_t size, addr_t priority_addr, addr_t timeout_addr) {
    STRACE("mq_timedreceive(%d, %#llx, %lld, %#llx, %#llx)", f, (long long) msg_addr, (long long) size, (long long) priority_addr, (long long) timeout_addr);
    struct timespec timeout;
    int err = mq_read_timeout(timeout_addr, &timeout);
    if (err < 0)
        return err;
    struct fd *fd;
    err = mq_get(f, O_WRONLY_, &fd);
    if (err < 0)
        return err;
    struct mqueue *queue = fd->mqueue.queue;
    if (size < (qword_t) queue->message_size) {
        fd_close(fd);
        return _EMSGSIZE;
    }

    struct mq_message *message = NULL;
    lock(&mq_lock);
    queue->receivers++;
    while (queue->count == 0 && err == 0)
        err = mq_wait(fd, timeout_addr != 0 ? &timeout : NULL);
    queue->receivers--;
    if (err == 0) {
        message = list_first_entry(&queue->messages, struct mq_message, links);
        list_remove(&message->links);
        queue->count--;
        notify(&queue->changed);
    }
    unlock(&mq_lock);
    if (err == 0) {
        mq_wakeup_polls(queue);
        err = message->size;
        if (user_write(msg_addr, message->data, message->size) ||
                (priority_addr != 0 && user_put(priority_addr, message->priority)))
            err = _EFAULT;
        free(message);
    }
    fd_close(fd);
    return err;
}

int_t sys_mq_notify(fd_t f, addr_t event_addr) {
    STRACE("mq_notify(%d, %#llx)", f, (long long) event_addr);
    struct sigevent_ event;
    if (event_addr != 0) {
        if (user_get(event_addr, event))
            return _EFAULT;
        if (event.method != SIGEV_SIGNAL_ && event.method != SIGEV_NONE_)
            return _EINVAL;
        if (event.method == SIGEV_SIGNAL_ && (event.signo < 1 || event.signo >= NUM_SIGS))
            return _EINVAL;
    }
    struct fd *fd;
    int err = mq_get(f, -1, &fd);
    if (err < 0)
        return err;
    lock(&mq_lock);
    struct mqueue *queue = fd->mqueue.queue;
    if (event_addr == 0) {
        if (queue->notify_pid == current->tgid)
            queue->notify_pid = 0;
    } else if (queue->notify_pid != 0) {
        err = _EBUSY;
    } else {
        queue->notify_pid = current->tgid;
        queue->notify = event;
    }
    unlock(&mq_lock);
    fd_close(fd);
    return err;
}

int_t sys_mq_getsetattr(fd_t f, addr_t new_addr, addr_t old_addr) {
    STRACE("mq_getsetattr(%d, %#llx, %#llx)", f, (long long) new_addr, (long long) old_addr);
    struct mq_attr_ new_attr, old_attr = {};
    if (new_addr != 0) {
        if (user_get(new_addr, new_attr))
            return _EFAULT;
        if (new_attr.flags & ~O_NONBLOCK_)
            return _EINVAL;
    }
    struct fd *fd;
    int err = mq_get(f, -1, &fd);
    if (err < 0)
        return err;
    lock(&mq_lock);
    struct mqueue *queue = fd->mqueue.queue;
    old_attr.flags = fd->flags & O_NONBLOCK_;
    old_attr.max_messages = queue->max_messages;
    old_attr.message_size = queue->message_size;
    old_attr.count = queue->count;
    if (new_addr != 0)
        fd->flags = (fd->flags & ~O_NONBLOCK_) | new_attr.flags;
    unlock(&mq_lock);
    fd_close(fd);
    if (old_addr != 0 && user_put(old_addr, old_attr))
        return _EFAULT;
    return 0;
}

static int mqueue_poll(struct fd *fd) {
    lock(&mq_lock);
    struct mqueue *queue = fd->mqueue.queue;
    int types = 0;
    if (queue->count > 0)
        types |= POLL_READ;
    if (queue->count < queue->max_messages)
        types |= POLL_WRITE;
    unlock(&mq_lock);
    return types;
}

static int mqueue_close(struct fd *fd) {
    if (fd->mqueue.queue == NULL)
        return 0;
    lock(&mq_lock);
    struct mqueue *queue = fd->mqueue.queue;
    if (queue->notify_pid != 0 && current != NULL && queue->notify_pid == current->tgid)
        queue->notify_pid = 0;
    list_remove(&fd->kernel_links);
    mq_free_if_unused(queue);
    unlock(&mq_lock);
    return 0;
}

static struct fd_ops mqueue_ops = {
    .poll = mqueue_poll,
    .close = mqueue_close,
};
