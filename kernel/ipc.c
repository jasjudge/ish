#include <string.h>
#include <limits.h>
#include "kernel/calls.h"
#include "kernel/fs.h"
#include "kernel/mm.h"
#include "kernel/task.h"
#include "fs/fd.h"
#include "util/timer.h"

// System V shared memory, semaphores, and message queues

int_t sys_ipc(uint_t call, int_t first, int_t second, int_t third, addr_t ptr, int_t fifth) {
    STRACE("ipc(%u, %d, %d, %d, %#x, %d)", call, first, second, third, ptr, fifth);
    return _ENOSYS;
}

#define IPC_PRIVATE_ 0
#define IPC_CREAT_ 01000
#define IPC_EXCL_ 02000
#define IPC_NOWAIT_ 04000

#define IPC_RMID_ 0
#define IPC_SET_ 1
#define IPC_STAT_ 2
#define IPC_INFO_ 3

#define IPC_R 4
#define IPC_W 2

struct ipc_perm_ {
    int_t key;
    uid_t_ uid;
    uid_t_ gid;
    uid_t_ cuid;
    uid_t_ cgid;
    dword_t mode;
    word_t seq;
    word_t _pad;
    qword_t _unused[2];
};

struct ipc_object {
    struct ipc_perm_ perm;
    int id;
    bool deleted;
    unsigned refcount; // for threads that are waiting, the table has one too
};

// There's one of these for each kind of object
#define IPC_MAX 4096
#define IPC_SEQ_MAX 32768
struct ipc_table {
    struct ipc_object *objects[IPC_MAX];
    int highest; // index, or -1
    int count;
    word_t seq;
};
static struct ipc_table shms = {.highest = -1}, sems = {.highest = -1}, msgs = {.highest = -1};
// for everything in this file
static lock_t ipc_lock = LOCK_INITIALIZER;

static qword_t now_seconds(void) {
    return timespec_now(CLOCK_REALTIME).tv_sec;
}

static struct ipc_object *ipc_find(struct ipc_table *table, int id) {
    if (id < 0)
        return NULL;
    struct ipc_object *object = table->objects[id % IPC_MAX];
    if (object == NULL || object->id != id)
        return NULL;
    return object;
}

static int ipc_check(struct ipc_object *object, int access) {
    if (superuser())
        return 0;
    struct ipc_perm_ *perm = &object->perm;
    int mode = perm->mode;
    if (current->euid == perm->uid || current->euid == perm->cuid)
        mode >>= 6;
    else if (current->egid == perm->gid || current->egid == perm->cgid)
        mode >>= 3;
    return (mode & access) == access ? 0 : _EACCES;
}
static bool ipc_is_owner(struct ipc_object *object) {
    return superuser() || current->euid == object->perm.uid || current->euid == object->perm.cuid;
}

// Finds an existing object. Returns 0 and sets *out to NULL if it has to be created.
static int ipc_get(struct ipc_table *table, int_t key, int_t flags, struct ipc_object **out) {
    *out = NULL;
    if (key != IPC_PRIVATE_) {
        for (int i = 0; i <= table->highest; i++) {
            struct ipc_object *object = table->objects[i];
            if (object == NULL || object->perm.key != key)
                continue;
            if (flags & IPC_CREAT_ && flags & IPC_EXCL_)
                return _EEXIST;
            // Asking for no permissions is fine
            int wanted = (flags | flags >> 3 | flags >> 6) & (IPC_R|IPC_W);
            int err = ipc_check(object, wanted);
            if (err < 0)
                return err;
            *out = object;
            return 0;
        }
        if (!(flags & IPC_CREAT_))
            return _ENOENT;
    }
    return 0;
}

static int ipc_add(struct ipc_table *table, struct ipc_object *object, int_t key, int_t flags) {
    int i = 0;
    while (i < IPC_MAX && table->objects[i] != NULL)
        i++;
    if (i == IPC_MAX)
        return _ENOSPC;
    // Use different ids each time, so that old ones don't refer to something new
    table->seq = (table->seq + 1) % IPC_SEQ_MAX;
    object->perm = (struct ipc_perm_) {
        .key = key,
        .uid = current->euid, .cuid = current->euid,
        .gid = current->egid, .cgid = current->egid,
        .mode = flags & 0777,
        .seq = table->seq,
    };
    object->id = table->seq * IPC_MAX + i;
    object->deleted = false;
    object->refcount = 1;
    table->objects[i] = object;
    table->count++;
    if (i > table->highest)
        table->highest = i;
    return object->id;
}

// The caller still has to drop the table's reference
static void ipc_remove(struct ipc_table *table, struct ipc_object *object) {
    table->objects[object->id % IPC_MAX] = NULL;
    table->count--;
    while (table->highest >= 0 && table->objects[table->highest] == NULL)
        table->highest--;
    object->deleted = true;
}

static int ipc_set(struct ipc_object *object, struct ipc_perm_ *perm) {
    if (!ipc_is_owner(object))
        return _EPERM;
    object->perm.uid = perm->uid;
    object->perm.gid = perm->gid;
    object->perm.mode = (object->perm.mode & ~0777) | (perm->mode & 0777);
    return 0;
}

// Shared memory

#define SHM_RDONLY_ 010000
#define SHM_RND_ 020000
#define SHM_REMAP_ 040000
#define SHM_EXEC_ 0100000
#define SHM_DEST_ 01000
#define SHM_LOCK_ 11
#define SHM_UNLOCK_ 12
#define SHM_STAT_ 13
#define SHM_INFO_ 14
#define SHM_STAT_ANY_ 15

struct shmid_ds_ {
    struct ipc_perm_ perm;
    qword_t segsz;
    qword_t atime, dtime, ctime;
    pid_t_ cpid, lpid;
    qword_t nattch;
    qword_t _unused[2];
};

struct shm {
    struct ipc_object object;
    struct fd *fd; // a file that's been deleted, see memfd.c
    qword_t size;
    qword_t atime, dtime, ctime;
    pid_t_ cpid, lpid;
};

// Every mapping has a reference to the file. After a fork, both processes use the same
// mapping, so this can be too low. What matters to programs is whether it's 0.
static qword_t shm_attach_count(struct shm *shm) {
    return shm->fd->refcount - 1;
}

static void shm_destroy(struct shm *shm) {
    fd_close(shm->fd);
    free(shm);
}

// Segments that were deleted while they were attached to something go away when they aren't
// attached anymore. Nothing keeps track of when that happens, so check every now and then.
static void shm_collect(void) {
    for (int i = shms.highest; i >= 0; i--) {
        struct shm *shm = (struct shm *) shms.objects[i];
        if (shm != NULL && shm->object.perm.mode & SHM_DEST_ && shm_attach_count(shm) == 0) {
            ipc_remove(&shms, &shm->object);
            shm_destroy(shm);
        }
    }
}

int_t sys_shmget(int_t key, qword_t size, int_t flags) {
    STRACE("shmget(%#x, %lld, %#o)", key, (long long) size, flags);
    lock(&ipc_lock);
    shm_collect();
    struct ipc_object *object;
    int res = ipc_get(&shms, key, flags, &object);
    if (res < 0)
        goto out;
    if (object != NULL) {
        res = ((struct shm *) object)->size < size ? _EINVAL : object->id;
        goto out;
    }

    res = _EINVAL;
    if (size == 0 || size > (qword_t) 1 << 40)
        goto out;
    struct fd *fd = memfd_open(0600);
    res = PTR_ERR(fd);
    if (IS_ERR(fd))
        goto out;
    qword_t file_size = (size + real_page_size - 1) / real_page_size * real_page_size;
    res = fd->mount->fs->fsetattr(fd, make_attr(size, file_size));
    struct shm *shm = NULL;
    if (res >= 0) {
        res = _ENOMEM;
        shm = calloc(1, sizeof(*shm));
    }
    if (shm == NULL) {
        fd_close(fd);
        goto out;
    }
    shm->fd = fd;
    shm->size = size;
    shm->ctime = now_seconds();
    shm->cpid = current->tgid;
    res = ipc_add(&shms, &shm->object, key, flags);
    if (res < 0)
        shm_destroy(shm);
out:
    unlock(&ipc_lock);
    return res;
}

addr_t sys_shmat(int_t id, addr_t addr, int_t flags) {
    STRACE("shmat(%d, %#llx, %#o)", id, (long long) addr, flags);
    if (PGOFFSET(addr) != 0) {
        if (!(flags & SHM_RND_))
            return _EINVAL;
        addr = addr & ~(addr_t) (PAGE_SIZE - 1);
    }
    if (addr == 0 && flags & SHM_REMAP_)
        return _EINVAL;

    lock(&ipc_lock);
    struct shm *shm = (struct shm *) ipc_find(&shms, id);
    if (shm == NULL) {
        unlock(&ipc_lock);
        return _EINVAL;
    }
    bool writable = !(flags & SHM_RDONLY_);
    int err = ipc_check(&shm->object, writable ? IPC_R|IPC_W : IPC_R);
    if (err < 0) {
        unlock(&ipc_lock);
        return err;
    }
    struct fd *fd = fd_retain(shm->fd);
    qword_t size = shm->size;
    unlock(&ipc_lock);

    dword_t prot = P_READ | (writable ? P_WRITE : 0) | (flags & SHM_EXEC_ ? P_EXEC : 0);
    addr_t res;
    write_wrlock(&current->mem->lock);
    if (addr != 0 && !(flags & SHM_REMAP_) && !pt_is_hole(current->mem, PAGE(addr), (size + PAGE_SIZE - 1) / PAGE_SIZE))
        res = _EINVAL;
    else
        res = mmap_fd(fd, addr, size, prot, MMAP_SHARED | (addr != 0 ? MMAP_FIXED : 0), 0);
    write_wrunlock(&current->mem->lock);
    fd_close(fd);

    lock(&ipc_lock);
    shm = (struct shm *) ipc_find(&shms, id);
    if (shm != NULL && (sqword_t) res >= 0) {
        shm->atime = now_seconds();
        shm->lpid = current->tgid;
    }
    unlock(&ipc_lock);
    return res;
}

int_t sys_shmdt(addr_t addr) {
    STRACE("shmdt(%#llx)", (long long) addr);
    if (PGOFFSET(addr) != 0)
        return _EINVAL;
    lock(&ipc_lock);
    write_wrlock(&current->mem->lock);
    int err = _EINVAL;
    struct pt_entry *entry = mem_pt(current->mem, PAGE(addr));
    for (int i = 0; entry != NULL && entry->data->fd != NULL && i <= shms.highest; i++) {
        struct shm *shm = (struct shm *) shms.objects[i];
        if (shm == NULL || shm->fd != entry->data->fd || entry->offset != 0)
            continue;
        // Parts of it could have been replaced with something else
        struct data *data = entry->data;
        page_t end = PAGE(addr) + (shm->size + PAGE_SIZE - 1) / PAGE_SIZE;
        for (page_t page = PAGE(addr); page < end; page++) {
            entry = mem_pt(current->mem, page);
            if (entry != NULL && entry->data == data)
                pt_unmap_always(current->mem, page, 1);
        }
        shm->dtime = now_seconds();
        shm->lpid = current->tgid;
        err = 0;
        break;
    }
    write_wrunlock(&current->mem->lock);
    shm_collect();
    unlock(&ipc_lock);
    return err;
}

static void shm_stat(struct shm *shm, struct shmid_ds_ *ds) {
    *ds = (struct shmid_ds_) {
        .perm = shm->object.perm,
        .segsz = shm->size,
        .atime = shm->atime, .dtime = shm->dtime, .ctime = shm->ctime,
        .cpid = shm->cpid, .lpid = shm->lpid,
        .nattch = shm_attach_count(shm),
    };
}

int_t sys_shmctl(int_t id, int_t cmd, addr_t buf_addr) {
    STRACE("shmctl(%d, %d, %#llx)", id, cmd, (long long) buf_addr);
    struct shmid_ds_ ds = {};
    if (cmd == IPC_SET_ && user_get(buf_addr, ds))
        return _EFAULT;

    lock(&ipc_lock);
    shm_collect();
    int res = 0;
    if (cmd == IPC_INFO_) {
        struct { qword_t shmmax, shmmin, shmmni, shmseg, shmall, _unused[4]; } info = {(qword_t) 1 << 40, 1, IPC_MAX, IPC_MAX, (qword_t) 1 << 28};
        res = shms.highest < 0 ? 0 : shms.highest;
        unlock(&ipc_lock);
        return user_put(buf_addr, info) ? _EFAULT : res;
    }
    if (cmd == SHM_INFO_) {
        struct { int_t used_ids; qword_t tot, rss, swp, swap_attempts, swap_successes; } info = {shms.count};
        for (int i = 0; i <= shms.highest; i++)
            if (shms.objects[i] != NULL)
                info.tot += (((struct shm *) shms.objects[i])->size + PAGE_SIZE - 1) / PAGE_SIZE;
        info.rss = info.tot;
        res = shms.highest < 0 ? 0 : shms.highest;
        unlock(&ipc_lock);
        return user_put(buf_addr, info) ? _EFAULT : res;
    }

    bool by_index = cmd == SHM_STAT_ || cmd == SHM_STAT_ANY_;
    struct shm *shm = (struct shm *) (by_index ? (id >= 0 && id < IPC_MAX ? shms.objects[id] : NULL) : ipc_find(&shms, id));
    if (shm == NULL) {
        unlock(&ipc_lock);
        return _EINVAL;
    }
    switch (cmd) {
        case IPC_STAT_:
        case SHM_STAT_:
        case SHM_STAT_ANY_:
            if (cmd != SHM_STAT_ANY_)
                res = ipc_check(&shm->object, IPC_R);
            if (res >= 0) {
                shm_stat(shm, &ds);
                res = by_index ? shm->object.id : 0;
            }
            unlock(&ipc_lock);
            if (res >= 0 && user_put(buf_addr, ds))
                return _EFAULT;
            return res;
        case IPC_SET_:
            res = ipc_set(&shm->object, &ds.perm);
            if (res >= 0)
                shm->ctime = now_seconds();
            break;
        case IPC_RMID_:
            if (!ipc_is_owner(&shm->object)) {
                res = _EPERM;
                break;
            }
            // Nobody can find it with the key anymore, but it can still be attached with the id
            shm->object.perm.key = IPC_PRIVATE_;
            shm->object.perm.mode |= SHM_DEST_;
            shm_collect();
            break;
        case SHM_LOCK_:
        case SHM_UNLOCK_:
            break;
        default:
            res = _EINVAL;
    }
    unlock(&ipc_lock);
    return res;
}

// Semaphores

#define SEM_UNDO_ 0x1000
#define GETPID_ 11
#define GETVAL_ 12
#define GETALL_ 13
#define GETNCNT_ 14
#define GETZCNT_ 15
#define SETVAL_ 16
#define SETALL_ 17
#define SEM_STAT_ 18
#define SEM_INFO_ 19
#define SEM_STAT_ANY_ 20

#define SEMVMX 32767
#define SEMMSL 32000
#define SEMOPM 500

struct semid_ds_ {
    struct ipc_perm_ perm;
    qword_t otime, ctime;
    qword_t nsems;
    qword_t _unused[2];
};

struct sembuf_ {
    word_t num;
    int16_t op;
    int16_t flags;
};

struct sem {
    int value;
    pid_t_ pid;
    int waiting_increase, waiting_zero;
};

struct sem_set {
    struct ipc_object object;
    qword_t otime, ctime;
    cond_t changed;
    struct list undos;
    int count;
    struct sem sems[];
};

// What has to be added to the semaphores when the process exits
struct sem_undo {
    pid_t_ tgid;
    struct list links;
    int adjustments[];
};

static void sem_put(struct sem_set *set) {
    if (--set->object.refcount != 0)
        return;
    struct sem_undo *undo, *tmp;
    list_for_each_entry_safe(&set->undos, undo, tmp, links) {
        list_remove(&undo->links);
        free(undo);
    }
    cond_destroy(&set->changed);
    free(set);
}

static struct sem_undo *sem_get_undo(struct sem_set *set, bool create) {
    struct sem_undo *undo;
    list_for_each_entry(&set->undos, undo, links)
        if (undo->tgid == current->tgid)
            return undo;
    if (!create)
        return NULL;
    undo = calloc(1, sizeof(*undo) + set->count * sizeof(undo->adjustments[0]));
    if (undo != NULL) {
        undo->tgid = current->tgid;
        list_add(&set->undos, &undo->links);
    }
    return undo;
}

int_t sys_semget(int_t key, int_t count, int_t flags) {
    STRACE("semget(%#x, %d, %#o)", key, count, flags);
    if (count < 0 || count > SEMMSL)
        return _EINVAL;
    lock(&ipc_lock);
    struct ipc_object *object;
    int res = ipc_get(&sems, key, flags, &object);
    if (res < 0)
        goto out;
    if (object != NULL) {
        res = ((struct sem_set *) object)->count < count ? _EINVAL : object->id;
        goto out;
    }
    res = _EINVAL;
    if (count == 0)
        goto out;
    struct sem_set *set = calloc(1, sizeof(*set) + count * sizeof(set->sems[0]));
    res = _ENOMEM;
    if (set == NULL)
        goto out;
    cond_init(&set->changed);
    list_init(&set->undos);
    set->count = count;
    set->ctime = now_seconds();
    res = ipc_add(&sems, &set->object, key, flags);
    if (res < 0) {
        cond_destroy(&set->changed);
        free(set);
    }
out:
    unlock(&ipc_lock);
    return res;
}

// Do all of the operations or none of them. Returns _EAGAIN and sets *blocked to which one
// can't be done yet.
static int sem_try(struct sem_set *set, struct sembuf_ *ops, int count, struct sem_undo *undo, int *blocked) {
    int i;
    int err = 0;
    for (i = 0; i < count; i++) {
        struct sem *sem = &set->sems[ops[i].num];
        int op = ops[i].op;
        if (op == 0 ? sem->value != 0 : sem->value + op < 0) {
            err = _EAGAIN;
            *blocked = i;
            break;
        }
        if (sem->value + op > SEMVMX) {
            err = _ERANGE;
            break;
        }
        sem->value += op;
    }
    if (err < 0) {
        while (i-- > 0)
            set->sems[ops[i].num].value -= ops[i].op;
        return err;
    }
    for (i = 0; i < count; i++) {
        set->sems[ops[i].num].pid = current->tgid;
        if (ops[i].flags & SEM_UNDO_)
            undo->adjustments[ops[i].num] -= ops[i].op;
    }
    set->otime = now_seconds();
    return 0;
}

static int do_semtimedop(int_t id, addr_t ops_addr, dword_t count, struct timespec *timeout) {
    if (count == 0)
        return _EINVAL;
    if (count > SEMOPM)
        return _E2BIG;
    struct sembuf_ ops[count];
    if (user_read(ops_addr, ops, sizeof(ops)))
        return _EFAULT;
    struct timespec end = {};
    if (timeout != NULL)
        end = timespec_add(timespec_now(CLOCK_MONOTONIC), *timeout);

    lock(&ipc_lock);
    struct sem_set *set = (struct sem_set *) ipc_find(&sems, id);
    int err = _EINVAL;
    if (set == NULL)
        goto out_unlock;
    bool alter = false, want_undo = false;
    for (dword_t i = 0; i < count; i++) {
        err = _EFBIG;
        if (ops[i].num >= set->count)
            goto out_unlock;
        alter |= ops[i].op != 0;
        want_undo |= !!(ops[i].flags & SEM_UNDO_);
    }
    err = ipc_check(&set->object, alter ? IPC_W : IPC_R);
    if (err < 0)
        goto out_unlock;
    struct sem_undo *undo = NULL;
    if (want_undo) {
        undo = sem_get_undo(set, true);
        err = _ENOMEM;
        if (undo == NULL)
            goto out_unlock;
    }

    set->object.refcount++;
    for (;;) {
        int blocked = 0;
        err = sem_try(set, ops, count, undo, &blocked);
        if (err == 0 && alter)
            notify(&set->changed);
        if (err != _EAGAIN || ops[blocked].flags & IPC_NOWAIT_)
            break;

        struct timespec left;
        if (timeout != NULL) {
            left = timespec_subtract(end, timespec_now(CLOCK_MONOTONIC));
            if (!timespec_positive(left))
                break;
        }
        struct sem *sem = &set->sems[ops[blocked].num];
        int *waiting = ops[blocked].op == 0 ? &sem->waiting_zero : &sem->waiting_increase;
        ++*waiting;
        int wait_err = wait_for(&set->changed, &ipc_lock, timeout != NULL ? &left : NULL);
        --*waiting;
        if (set->object.deleted) {
            err = _EIDRM;
            break;
        }
        if (wait_err == _EINTR) {
            err = _EINTR;
            break;
        }
    }
    sem_put(set);
out_unlock:
    unlock(&ipc_lock);
    return err;
}

int_t sys_semtimedop(int_t id, addr_t ops_addr, dword_t count, addr_t timeout_addr) {
    STRACE("semtimedop(%d, %#llx, %d, %#llx)", id, (long long) ops_addr, count, (long long) timeout_addr);
    struct timespec timeout;
    if (timeout_addr != 0) {
        struct timespec_ user_timeout;
        if (user_get(timeout_addr, user_timeout))
            return _EFAULT;
        if (user_timeout.sec < 0 || user_timeout.nsec < 0 || user_timeout.nsec >= 1000000000)
            return _EINVAL;
        timeout = (struct timespec) {.tv_sec = user_timeout.sec, .tv_nsec = user_timeout.nsec};
    }
    return do_semtimedop(id, ops_addr, count, timeout_addr != 0 ? &timeout : NULL);
}
int_t sys_semop(int_t id, addr_t ops_addr, dword_t count) {
    STRACE("semop(%d, %#llx, %d)", id, (long long) ops_addr, count);
    return do_semtimedop(id, ops_addr, count, NULL);
}

static void sem_clear_undo(struct sem_set *set, int num) {
    struct sem_undo *undo;
    list_for_each_entry(&set->undos, undo, links)
        undo->adjustments[num] = 0;
}

int_t sys_semctl(int_t id, int_t num, int_t cmd, addr_t arg) {
    STRACE("semctl(%d, %d, %d, %#llx)", id, num, cmd, (long long) arg);
    struct semid_ds_ ds = {};
    if (cmd == IPC_SET_ && user_get(arg, ds))
        return _EFAULT;

    lock(&ipc_lock);
    int res = 0;
    if (cmd == IPC_INFO_ || cmd == SEM_INFO_) {
        struct { int_t semmap, semmni, semmns, semmnu, semmsl, semopm, semume, semusz, semvmx, semaem; } info =
            {SEMMSL * 10, IPC_MAX, SEMMSL * 10, SEMMSL * 10, SEMMSL, SEMOPM, SEMOPM, 20, SEMVMX, SEMVMX};
        if (cmd == SEM_INFO_) {
            info.semusz = sems.count;
            info.semaem = 0;
            for (int i = 0; i <= sems.highest; i++)
                if (sems.objects[i] != NULL)
                    info.semaem += ((struct sem_set *) sems.objects[i])->count;
        }
        res = sems.highest < 0 ? 0 : sems.highest;
        unlock(&ipc_lock);
        return user_put(arg, info) ? _EFAULT : res;
    }

    bool by_index = cmd == SEM_STAT_ || cmd == SEM_STAT_ANY_;
    struct sem_set *set = (struct sem_set *) (by_index ? (id >= 0 && id < IPC_MAX ? sems.objects[id] : NULL) : ipc_find(&sems, id));
    res = _EINVAL;
    if (set == NULL)
        goto out;
    bool uses_num = cmd == GETPID_ || cmd == GETVAL_ || cmd == GETNCNT_ || cmd == GETZCNT_ || cmd == SETVAL_;
    if (uses_num && (num < 0 || num >= set->count))
        goto out;
    if (cmd == SETVAL_ || cmd == SETALL_)
        res = ipc_check(&set->object, IPC_W);
    else if (cmd != IPC_SET_ && cmd != IPC_RMID_ && cmd != SEM_STAT_ANY_)
        res = ipc_check(&set->object, IPC_R);
    else
        res = 0;
    if (res < 0)
        goto out;

    word_t *values = NULL;
    switch (cmd) {
        case GETPID_: res = set->sems[num].pid; break;
        case GETVAL_: res = set->sems[num].value; break;
        case GETNCNT_: res = set->sems[num].waiting_increase; break;
        case GETZCNT_: res = set->sems[num].waiting_zero; break;
        case SETVAL_:
            res = _ERANGE;
            if ((int_t) arg < 0 || (int_t) arg > SEMVMX)
                break;
            set->sems[num].value = (int_t) arg;
            set->sems[num].pid = current->tgid;
            sem_clear_undo(set, num);
            set->ctime = now_seconds();
            notify(&set->changed);
            res = 0;
            break;
        case GETALL_:
        case SETALL_: {
            size_t size = set->count * sizeof(values[0]);
            int count = set->count;
            res = _ENOMEM;
            values = malloc(size);
            if (values == NULL)
                break;
            if (cmd == GETALL_) {
                for (int i = 0; i < count; i++)
                    values[i] = set->sems[i].value;
                unlock(&ipc_lock);
                res = user_write(arg, values, size) ? _EFAULT : 0;
                free(values);
                return res;
            }
            // Reading memory can wait for something, so don't do it with the lock
            set->object.refcount++;
            unlock(&ipc_lock);
            res = user_read(arg, values, size) ? _EFAULT : 0;
            lock(&ipc_lock);
            if (res == 0 && set->object.deleted)
                res = _EIDRM;
            for (int i = 0; res == 0 && i < count; i++)
                if (values[i] > SEMVMX)
                    res = _ERANGE;
            if (res == 0) {
                for (int i = 0; i < count; i++) {
                    set->sems[i].value = values[i];
                    set->sems[i].pid = current->tgid;
                    sem_clear_undo(set, i);
                }
                set->ctime = now_seconds();
                notify(&set->changed);
            }
            free(values);
            sem_put(set);
            break;
        }
        case IPC_STAT_:
        case SEM_STAT_:
        case SEM_STAT_ANY_:
            ds = (struct semid_ds_) {.perm = set->object.perm, .otime = set->otime, .ctime = set->ctime, .nsems = set->count};
            res = by_index ? set->object.id : 0;
            unlock(&ipc_lock);
            return user_put(arg, ds) ? _EFAULT : res;
        case IPC_SET_:
            res = ipc_set(&set->object, &ds.perm);
            if (res >= 0)
                set->ctime = now_seconds();
            break;
        case IPC_RMID_:
            res = _EPERM;
            if (!ipc_is_owner(&set->object))
                break;
            ipc_remove(&sems, &set->object);
            notify(&set->changed);
            sem_put(set);
            res = 0;
            break;
        default:
            res = _EINVAL;
    }
out:
    unlock(&ipc_lock);
    return res;
}

// Called when the last thread of a process exits
void ipc_exit(pid_t_ tgid) {
    lock(&ipc_lock);
    for (int i = 0; i <= sems.highest; i++) {
        struct sem_set *set = (struct sem_set *) sems.objects[i];
        if (set == NULL)
            continue;
        struct sem_undo *undo, *tmp;
        list_for_each_entry_safe(&set->undos, undo, tmp, links) {
            if (undo->tgid != tgid)
                continue;
            for (int j = 0; j < set->count; j++) {
                if (undo->adjustments[j] == 0)
                    continue;
                int value = set->sems[j].value + undo->adjustments[j];
                set->sems[j].value = value < 0 ? 0 : value > SEMVMX ? SEMVMX : value;
                set->sems[j].pid = tgid;
            }
            list_remove(&undo->links);
            free(undo);
            notify(&set->changed);
        }
    }
    unlock(&ipc_lock);
}

// Message queues

#define MSG_NOERROR_ 010000
#define MSG_EXCEPT_ 020000
#define MSG_COPY_ 040000
#define MSG_STAT_ 11
#define MSG_INFO_ 12
#define MSG_STAT_ANY_ 13

#define MSGMAX 65536
#define MSGMNB 65536

struct msqid_ds_ {
    struct ipc_perm_ perm;
    qword_t stime, rtime, ctime;
    qword_t cbytes, qnum, qbytes;
    pid_t_ lspid, lrpid;
    qword_t _unused[2];
};

struct msg {
    struct list links;
    sqword_t type;
    size_t size;
    char data[];
};

struct msg_queue {
    struct ipc_object object;
    qword_t stime, rtime, ctime;
    qword_t bytes, count, max_bytes;
    pid_t_ lspid, lrpid;
    cond_t changed;
    struct list messages;
};

static void msg_put(struct msg_queue *queue) {
    if (--queue->object.refcount != 0)
        return;
    struct msg *msg, *tmp;
    list_for_each_entry_safe(&queue->messages, msg, tmp, links) {
        list_remove(&msg->links);
        free(msg);
    }
    cond_destroy(&queue->changed);
    free(queue);
}

int_t sys_msgget(int_t key, int_t flags) {
    STRACE("msgget(%#x, %#o)", key, flags);
    lock(&ipc_lock);
    struct ipc_object *object;
    int res = ipc_get(&msgs, key, flags, &object);
    if (res >= 0 && object != NULL) {
        res = object->id;
    } else if (res >= 0) {
        struct msg_queue *queue = calloc(1, sizeof(*queue));
        res = _ENOMEM;
        if (queue != NULL) {
            cond_init(&queue->changed);
            list_init(&queue->messages);
            queue->max_bytes = MSGMNB;
            queue->ctime = now_seconds();
            res = ipc_add(&msgs, &queue->object, key, flags);
            if (res < 0) {
                cond_destroy(&queue->changed);
                free(queue);
            }
        }
    }
    unlock(&ipc_lock);
    return res;
}

int_t sys_msgsnd(int_t id, addr_t msg_addr, qword_t size, int_t flags) {
    STRACE("msgsnd(%d, %#llx, %lld, %#o)", id, (long long) msg_addr, (long long) size, flags);
    if (size > MSGMAX)
        return _EINVAL;
    struct msg *msg = malloc(sizeof(*msg) + size);
    if (msg == NULL)
        return _ENOMEM;
    msg->size = size;
    if (user_get(msg_addr, msg->type) || user_read(msg_addr + sizeof(msg->type), msg->data, size)) {
        free(msg);
        return _EFAULT;
    }
    if (msg->type < 1) {
        free(msg);
        return _EINVAL;
    }

    lock(&ipc_lock);
    struct msg_queue *queue = (struct msg_queue *) ipc_find(&msgs, id);
    int err = queue == NULL ? _EINVAL : ipc_check(&queue->object, IPC_W);
    if (err < 0)
        goto out;
    queue->object.refcount++;
    while (queue->bytes + size > queue->max_bytes || queue->count >= queue->max_bytes) {
        err = _EAGAIN;
        if (flags & IPC_NOWAIT_)
            break;
        err = wait_for(&queue->changed, &ipc_lock, NULL);
        if (queue->object.deleted)
            err = _EIDRM;
        if (err < 0)
            break;
    }
    if (err == 0) {
        list_add_tail(&queue->messages, &msg->links);
        queue->bytes += size;
        queue->count++;
        queue->lspid = current->tgid;
        queue->stime = now_seconds();
        notify(&queue->changed);
        msg = NULL;
    }
    msg_put(queue);
out:
    unlock(&ipc_lock);
    free(msg);
    return err;
}

static struct msg *msg_find(struct msg_queue *queue, sqword_t type, int_t flags) {
    struct msg *msg, *best = NULL;
    list_for_each_entry(&queue->messages, msg, links) {
        if (type == 0)
            return msg;
        if (type > 0) {
            if ((msg->type == type) != !!(flags & MSG_EXCEPT_))
                return msg;
        } else if (msg->type <= -type && (best == NULL || msg->type < best->type)) {
            best = msg;
        }
    }
    return best;
}

qword_t sys_msgrcv(int_t id, addr_t msg_addr, qword_t size, sqword_t type, int_t flags) {
    STRACE("msgrcv(%d, %#llx, %lld, %lld, %#o)", id, (long long) msg_addr, (long long) size, (long long) type, flags);
    if ((sqword_t) size < 0 || flags & MSG_COPY_)
        return _EINVAL;
    lock(&ipc_lock);
    struct msg_queue *queue = (struct msg_queue *) ipc_find(&msgs, id);
    int err = queue == NULL ? _EINVAL : ipc_check(&queue->object, IPC_R);
    if (err < 0) {
        unlock(&ipc_lock);
        return err;
    }
    queue->object.refcount++;
    struct msg *msg;
    while ((msg = msg_find(queue, type, flags)) == NULL) {
        err = _ENOMSG;
        if (flags & IPC_NOWAIT_)
            break;
        err = wait_for(&queue->changed, &ipc_lock, NULL);
        if (queue->object.deleted)
            err = _EIDRM;
        if (err < 0)
            break;
    }
    if (msg != NULL && msg->size > size && !(flags & MSG_NOERROR_)) {
        err = _E2BIG;
        msg = NULL;
    }
    if (msg != NULL) {
        list_remove(&msg->links);
        queue->bytes -= msg->size;
        queue->count--;
        queue->lrpid = current->tgid;
        queue->rtime = now_seconds();
        notify(&queue->changed);
    }
    msg_put(queue);
    unlock(&ipc_lock);
    if (msg == NULL)
        return err;

    if (msg->size < size)
        size = msg->size;
    qword_t res = size;
    if (user_put(msg_addr, msg->type) || user_write(msg_addr + sizeof(msg->type), msg->data, size))
        res = _EFAULT;
    free(msg);
    return res;
}

int_t sys_msgctl(int_t id, int_t cmd, addr_t buf_addr) {
    STRACE("msgctl(%d, %d, %#llx)", id, cmd, (long long) buf_addr);
    struct msqid_ds_ ds = {};
    if (cmd == IPC_SET_ && user_get(buf_addr, ds))
        return _EFAULT;
    lock(&ipc_lock);
    int res = 0;
    if (cmd == IPC_INFO_ || cmd == MSG_INFO_) {
        struct { int_t msgpool, msgmap, msgmax, msgmnb, msgmni, msgssz, msgtql; word_t msgseg; } info = {0, 0, MSGMAX, MSGMNB, IPC_MAX, 16, MSGMNB, 0xffff};
        if (cmd == MSG_INFO_) {
            info.msgpool = msgs.count;
            info.msgtql = 0;
            for (int i = 0; i <= msgs.highest; i++) {
                struct msg_queue *queue = (struct msg_queue *) msgs.objects[i];
                if (queue != NULL) {
                    info.msgmap += queue->count;
                    info.msgtql += queue->bytes;
                }
            }
        }
        res = msgs.highest < 0 ? 0 : msgs.highest;
        unlock(&ipc_lock);
        return user_put(buf_addr, info) ? _EFAULT : res;
    }
    bool by_index = cmd == MSG_STAT_ || cmd == MSG_STAT_ANY_;
    struct msg_queue *queue = (struct msg_queue *) (by_index ? (id >= 0 && id < IPC_MAX ? msgs.objects[id] : NULL) : ipc_find(&msgs, id));
    if (queue == NULL) {
        unlock(&ipc_lock);
        return _EINVAL;
    }
    switch (cmd) {
        case IPC_STAT_:
        case MSG_STAT_:
        case MSG_STAT_ANY_:
            if (cmd != MSG_STAT_ANY_)
                res = ipc_check(&queue->object, IPC_R);
            if (res < 0)
                break;
            ds = (struct msqid_ds_) {
                .perm = queue->object.perm,
                .stime = queue->stime, .rtime = queue->rtime, .ctime = queue->ctime,
                .cbytes = queue->bytes, .qnum = queue->count, .qbytes = queue->max_bytes,
                .lspid = queue->lspid, .lrpid = queue->lrpid,
            };
            res = by_index ? queue->object.id : 0;
            unlock(&ipc_lock);
            return user_put(buf_addr, ds) ? _EFAULT : res;
        case IPC_SET_:
            if (ds.qbytes > MSGMNB && !superuser()) {
                res = _EPERM;
                break;
            }
            res = ipc_set(&queue->object, &ds.perm);
            if (res >= 0) {
                queue->max_bytes = ds.qbytes;
                queue->ctime = now_seconds();
                notify(&queue->changed);
            }
            break;
        case IPC_RMID_:
            if (!ipc_is_owner(&queue->object)) {
                res = _EPERM;
                break;
            }
            ipc_remove(&msgs, &queue->object);
            notify(&queue->changed);
            msg_put(queue);
            break;
        default:
            res = _EINVAL;
    }
    unlock(&ipc_lock);
    return res;
}
