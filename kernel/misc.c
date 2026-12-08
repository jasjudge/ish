#include <string.h>
#include "kernel/calls.h"
#include "kernel/seccomp.h"

#define PRCTL_SET_PDEATHSIG_ 1
#define PRCTL_GET_PDEATHSIG_ 2
#define PRCTL_GET_DUMPABLE_ 3
#define PRCTL_SET_DUMPABLE_ 4
#define PRCTL_SET_KEEPCAPS_ 8
#define PRCTL_SET_NAME_ 15
#define PRCTL_GET_NAME_ 16
#define PRCTL_SET_SECCOMP_ 22
#define SECCOMP_MODE_FILTER_ 2
#define PRCTL_SET_NO_NEW_PRIVS_ 38
#define PRCTL_GET_NO_NEW_PRIVS_ 39

int_t sys_prctl(dword_t option, addr_t arg2, addr_t arg3, addr_t arg4, addr_t arg5) {
    switch (option) {
        // Nothing dumps core here, but sftp-server, sshd and other hardened
        // programs set this at startup and exit when it fails.
        case PRCTL_GET_DUMPABLE_:
            STRACE("prctl(PR_GET_DUMPABLE)");
            return current->undumpable ? 0 : 1;
        case PRCTL_SET_DUMPABLE_:
            STRACE("prctl(PR_SET_DUMPABLE, %d)", arg2);
            if (arg2 > 1)
                return _EINVAL;
            current->undumpable = arg2 == 0;
            return 0;
        case PRCTL_SET_SECCOMP_:
            STRACE("prctl(PRCTL_SET_SECCOMP, %lld, %#llx)", (long long) arg2, (long long) arg3);
            if (arg2 != SECCOMP_MODE_FILTER_)
                return _EINVAL;
            return seccomp_add_filter(arg3);
        case PRCTL_SET_NO_NEW_PRIVS_:
            STRACE("prctl(PRCTL_SET_NO_NEW_PRIVS, %lld)", (long long) arg2);
            // there's no way to turn this off again
            if (arg2 != 1 || arg3 || arg4 || arg5)
                return _EINVAL;
            current->no_new_privs = true;
            return 0;
        case PRCTL_GET_NO_NEW_PRIVS_:
            STRACE("prctl(PRCTL_GET_NO_NEW_PRIVS)");
            if (arg2 || arg3 || arg4 || arg5)
                return _EINVAL;
            return current->no_new_privs;
        case PRCTL_SET_PDEATHSIG_:
            STRACE("prctl(PR_SET_PDEATHSIG, %d)", arg2);
            if (arg2 >= NUM_SIGS)
                return _EINVAL;
            current->parent_death_signal = arg2;
            return 0;
        case PRCTL_GET_PDEATHSIG_:
            STRACE("prctl(PR_GET_PDEATHSIG, %#llx)", (long long) arg2);
            return user_put(arg2, current->parent_death_signal) ? _EFAULT : 0;
        case PRCTL_GET_NAME_: {
            STRACE("prctl(PR_GET_NAME, %#llx)", (long long) arg2);
            char name[16] = {};
            strncpy(name, current->comm, sizeof(name) - 1);
            return user_put(arg2, name) ? _EFAULT : 0;
        }
        case PRCTL_SET_KEEPCAPS_:
            // stub
            return 0;
        case PRCTL_SET_NAME_: {
            char name[16];
            if (user_read_string(arg2, name, sizeof(name) - 1))
                return _EFAULT;
            name[sizeof(name) - 1] = '\0';
            STRACE("prctl(PRCTL_SET_NAME, \"%s\")", name);
            strcpy(current->comm, name);
            return 0;
        }
        default:
            STRACE("prctl(%#x)", option);
            return _EINVAL;
    }
}

int_t sys_arch_prctl(int_t code, addr_t addr) {
    STRACE("arch_prctl(%#x, %#x)", code, addr);
    return _EINVAL;
}

#define REBOOT_MAGIC1 0xfee1dead
#define REBOOT_MAGIC2 672274793
#define REBOOT_MAGIC2A 85072278
#define REBOOT_MAGIC2B 369367448
#define REBOOT_MAGIC2C 537993216

#define REBOOT_CMD_CAD_OFF 0
#define REBOOT_CMD_CAD_ON 0x89abcdef

int_t sys_reboot(int_t magic, int_t magic2, int_t cmd) {
    STRACE("reboot(%#x, %d, %d)", magic, magic2, cmd);
    if (!superuser())
        return _EPERM;
    if (magic != (int) REBOOT_MAGIC1 ||
            (magic2 != REBOOT_MAGIC2 &&
             magic2 != REBOOT_MAGIC2A &&
             magic2 != REBOOT_MAGIC2B &&
             magic2 != REBOOT_MAGIC2C))
        return _EINVAL;

    switch (cmd) {
        case REBOOT_CMD_CAD_ON:
        case REBOOT_CMD_CAD_OFF:
            return 0;
        default:
            return _EPERM;
    }
}

// Things that aren't allowed here even for root, like in a container. It's better to say that
// than that the kernel is too old.
int_t syscall_not_allowed(void) {
    return _EPERM;
}

#define CLONE_FS_ 0x200
#define CLONE_FILES_ 0x400
#define CLONE_SYSVSEM_ 0x40000
int_t sys_unshare(dword_t flags) {
    STRACE("unshare(%#x)", flags);
    // Everything else is for making containers
    if (flags & ~(CLONE_FS_|CLONE_FILES_|CLONE_SYSVSEM_))
        return _EPERM;
    if (flags & CLONE_FILES_ && current->files->refcount > 1) {
        struct fdtable *files = fdtable_copy(current->files);
        if (IS_ERR(files))
            return PTR_ERR(files);
        struct fdtable *old_files = current->files;
        lock(&pids_lock); // for anyone looking at this in /proc
        current->files = files;
        unlock(&pids_lock);
        fdtable_release(old_files);
    }
    if (flags & CLONE_FS_ && current->fs->refcount > 1) {
        struct fs_info *fs = fs_info_copy(current->fs);
        struct fs_info *old_fs = current->fs;
        current->fs = fs;
        fs_info_release(old_fs);
    }
    return 0;
}

#define IOV_MAX_ 1024
struct vm_iovec_ {
    qword_t base, len;
};

// Copies between the current process and another one
static sqword_t process_vm_copy(pid_t_ pid, addr_t local_addr, qword_t local_count, addr_t remote_addr, qword_t remote_count, qword_t flags, bool write) {
    if (flags != 0 || local_count > IOV_MAX_ || remote_count > IOV_MAX_)
        return _EINVAL;
    struct vm_iovec_ local[local_count + 1], remote[remote_count + 1];
    if (user_read(local_addr, local, local_count * sizeof(local[0])) || user_read(remote_addr, remote, remote_count * sizeof(remote[0])))
        return _EFAULT;

    lock(&pids_lock);
    struct task *task = pid_get_task(pid);
    if (task == NULL || task->exiting) {
        unlock(&pids_lock);
        return _ESRCH;
    }
    if (!superuser() && (current->uid != task->uid || current->uid != task->suid || task->undumpable)) {
        unlock(&pids_lock);
        return _EPERM;
    }
    lock(&task->general_lock);
    struct mm *mm = task->mm;
    if (mm != NULL)
        mm_retain(mm);
    unlock(&task->general_lock);
    unlock(&pids_lock);
    if (mm == NULL)
        return _ESRCH;

    sqword_t total = 0;
    sqword_t err = 0;
    qword_t l = 0, r = 0, local_done = 0, remote_done = 0;
    char buf[PAGE_SIZE];
    while (l < local_count && r < remote_count) {
        if (local_done == local[l].len) {
            l++;
            local_done = 0;
            continue;
        }
        if (remote_done == remote[r].len) {
            r++;
            remote_done = 0;
            continue;
        }
        addr_t remote_ptr = remote[r].base + remote_done;
        qword_t size = PAGE_SIZE - PGOFFSET(remote_ptr);
        if (size > local[l].len - local_done)
            size = local[l].len - local_done;
        if (size > remote[r].len - remote_done)
            size = remote[r].len - remote_done;

        err = _EFAULT;
        if (write && user_read(local[l].base + local_done, buf, size))
            break;
        read_wrlock(&mm->mem.lock);
        char *ptr = mem_ptr(&mm->mem, remote_ptr, write ? MEM_WRITE : MEM_READ);
        if (ptr != NULL)
            memcpy(write ? ptr : buf, write ? buf : ptr, size);
        read_wrunlock(&mm->mem.lock);
        if (ptr == NULL)
            break;
        if (!write && user_write(local[l].base + local_done, buf, size))
            break;
        err = 0;
        local_done += size;
        remote_done += size;
        total += size;
    }
    mm_release(mm);
    return total > 0 ? total : err;
}
sqword_t sys_process_vm_readv(pid_t_ pid, addr_t local, qword_t local_count, addr_t remote, qword_t remote_count, qword_t flags) {
    STRACE("process_vm_readv(%d, %#llx, %lld, %#llx, %lld)", pid, (long long) local, (long long) local_count, (long long) remote, (long long) remote_count);
    return process_vm_copy(pid, local, local_count, remote, remote_count, flags, false);
}
sqword_t sys_process_vm_writev(pid_t_ pid, addr_t local, qword_t local_count, addr_t remote, qword_t remote_count, qword_t flags) {
    STRACE("process_vm_writev(%d, %#llx, %lld, %#llx, %lld)", pid, (long long) local, (long long) local_count, (long long) remote, (long long) remote_count);
    return process_vm_copy(pid, local, local_count, remote, remote_count, flags, true);
}
