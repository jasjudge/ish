#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#if __APPLE__
#include <sys/xattr.h>
#endif
#include "kernel/calls.h"
#include "kernel/fs.h"
#include "fs/fd.h"
#include "fs/fix_path.h"
#include "fs/path.h"

// Extended attributes. They're stored as extended attributes of the file on the host, with
// this in front of the name, so that they don't get mixed up with the ones from the system.
#define PREFIX "app.shellix."

#define XATTR_NAME_MAX 255
#define XATTR_SIZE_MAX 65536
#define XATTR_CREATE_ 1
#define XATTR_REPLACE_ 2

#if __APPLE__

extern const struct fs_ops fakefs, realfs;

static int xattr_errno(void) {
    switch (errno) {
        case ENOATTR: return _ENODATA;
        case ERANGE: return _ERANGE;
        case ENOTSUP: return _ENOTSUP;
        case EPERM: return _EPERM;
        case E2BIG: return _E2BIG;
    }
    return errno_map();
}

// Opens the host's version of a file. Symlinks and devices are normal files in a fakefs.
static int host_open(struct mount *mount, const char *path) {
    if (mount->fs != &fakefs && mount->fs != &tmpfs && mount->fs != &realfs)
        return _ENOTSUP;
    int fd = openat(mount->root_fd, fix_path(path), O_RDONLY | O_NONBLOCK | O_CLOEXEC | (mount->fs == &realfs ? O_SYMLINK : O_NOFOLLOW));
    if (fd < 0)
        return errno_map();
    return fd;
}

struct xattr_target {
    int host_fd;
    struct statbuf stat;
    bool readonly; // on a read-only mount
};

static int target_path(addr_t path_addr, bool follow, struct xattr_target *target) {
    char raw[MAX_PATH], path[MAX_PATH];
    if (user_read_string(path_addr, raw, sizeof(raw)))
        return _EFAULT;
    int err = generic_statat(AT_PWD, raw, &target->stat, follow);
    if (err < 0)
        return err;
    err = path_normalize(AT_PWD, raw, path, follow ? N_SYMLINK_FOLLOW : N_SYMLINK_NOFOLLOW);
    if (err < 0)
        return err;
    struct mount *bind;
    struct mount *mount = find_mount_and_trim_path_bind(path, &bind);
    target->readonly = mount_is_readonly(mount, bind);
    if (bind != NULL)
        mount_release(bind);
    target->host_fd = host_open(mount, path);
    mount_release(mount);
    return target->host_fd < 0 ? target->host_fd : 0;
}

static int target_fd(fd_t f, struct xattr_target *target) {
    struct fd *fd = f_get(f);
    if (fd == NULL)
        return _EBADF;
    if (fd->mount->fs != &fakefs && fd->mount->fs != &tmpfs && fd->mount->fs != &realfs)
        return _ENOTSUP;
    int err = fd->mount->fs->fstat(fd, &target->stat);
    if (err < 0)
        return err;
    target->readonly = fd_on_readonly_mount(fd);
    target->host_fd = dup(fd->real_fd);
    return target->host_fd < 0 ? errno_map() : 0;
}

// Reads the name and adds the prefix
static int read_name(addr_t name_addr, char *name) {
    strcpy(name, PREFIX);
    size_t prefix_len = strlen(PREFIX);
    if (user_read_string(name_addr, name + prefix_len, XATTR_NAME_MAX + 2))
        return _EFAULT;
    size_t len = strnlen(name + prefix_len, XATTR_NAME_MAX + 2);
    if (len == 0 || len > XATTR_NAME_MAX)
        return _ERANGE;
    return 0;
}
#define NAME_SIZE (sizeof(PREFIX) + XATTR_NAME_MAX + 2)

static bool has_namespace(const char *name, const char *namespace) {
    return strncmp(name + strlen(PREFIX), namespace, strlen(namespace)) == 0;
}

static int check_access(struct xattr_target *target, const char *name, bool write) {
    if (has_namespace(name, "user.")) {
        // These are only for files and directories
        if (!S_ISREG(target->stat.mode) && !S_ISDIR(target->stat.mode))
            return write ? _EPERM : _ENODATA;
        if (write && S_ISDIR(target->stat.mode) && target->stat.mode & S_ISVTX && !superuser() && current->euid != target->stat.uid)
            return _EPERM;
        return access_check(&target->stat, write ? AC_W : AC_R);
    }
    if (has_namespace(name, "trusted."))
        return superuser() ? 0 : write ? _EPERM : _ENODATA;
    if (has_namespace(name, "security."))
        return write && !superuser() ? _EPERM : 0;
    // ACLs, and anything else that doesn't exist
    return _ENOTSUP;
}

static int_t do_setxattr(struct xattr_target *target, addr_t name_addr, addr_t value_addr, qword_t size, int_t flags) {
    char name[NAME_SIZE];
    int err = read_name(name_addr, name);
    if (err < 0)
        return err;
    if (flags & ~(XATTR_CREATE_|XATTR_REPLACE_))
        return _EINVAL;
    if (size > XATTR_SIZE_MAX)
        return _E2BIG;
    if (target->readonly)
        return _EROFS;
    err = check_access(target, name, true);
    if (err < 0)
        return err;
    char *value = malloc(size + 1);
    if (value == NULL)
        return _ENOMEM;
    if (size != 0 && user_read(value_addr, value, size))
        err = _EFAULT;
    else if (fsetxattr(target->host_fd, name, value, size, 0, (flags & XATTR_CREATE_ ? XATTR_CREATE : 0) | (flags & XATTR_REPLACE_ ? XATTR_REPLACE : 0)) < 0)
        err = xattr_errno();
    free(value);
    return err;
}

static int_t do_getxattr(struct xattr_target *target, addr_t name_addr, addr_t value_addr, qword_t size) {
    char name[NAME_SIZE];
    int err = read_name(name_addr, name);
    if (err < 0)
        return err;
    err = check_access(target, name, false);
    if (err < 0)
        return err;
    ssize_t needed = fgetxattr(target->host_fd, name, NULL, 0, 0, 0);
    if (needed < 0)
        return xattr_errno();
    if (size == 0)
        return needed;
    if ((qword_t) needed > size)
        return _ERANGE;
    char *value = malloc(needed + 1);
    if (value == NULL)
        return _ENOMEM;
    ssize_t res = fgetxattr(target->host_fd, name, value, needed, 0, 0);
    if (res < 0)
        res = xattr_errno();
    else if (res > 0 && user_write(value_addr, value, res))
        res = _EFAULT;
    free(value);
    return res;
}

static int_t do_listxattr(struct xattr_target *target, addr_t list_addr, qword_t size) {
    ssize_t host_size = flistxattr(target->host_fd, NULL, 0, 0);
    if (host_size < 0)
        return xattr_errno();
    char *list = malloc(host_size + 1);
    if (list == NULL)
        return _ENOMEM;
    host_size = flistxattr(target->host_fd, list, host_size, 0);
    if (host_size < 0) {
        free(list);
        return xattr_errno();
    }
    // Only keep our own, without the prefix
    size_t total = 0;
    for (char *name = list, *next; name < list + host_size; name = next) {
        next = name + strlen(name) + 1;
        if (strncmp(name, PREFIX, strlen(PREFIX)) != 0 || (has_namespace(name, "trusted.") && !superuser()))
            continue;
        size_t len = next - name - strlen(PREFIX);
        memmove(list + total, name + strlen(PREFIX), len);
        total += len;
    }
    int_t res = total;
    if (size != 0 && total > size)
        res = _ERANGE;
    else if (size != 0 && total != 0 && user_write(list_addr, list, total))
        res = _EFAULT;
    free(list);
    return res;
}

static int_t do_removexattr(struct xattr_target *target, addr_t name_addr) {
    char name[NAME_SIZE];
    int err = read_name(name_addr, name);
    if (err < 0)
        return err;
    if (target->readonly)
        return _EROFS;
    err = check_access(target, name, true);
    if (err < 0)
        return err;
    if (fremovexattr(target->host_fd, name, 0) < 0)
        return xattr_errno();
    return 0;
}

#define WITH_TARGET(get_target, call) do { \
        struct xattr_target target; \
        int err = get_target; \
        if (err < 0) \
            return err; \
        int_t res = call; \
        close(target.host_fd); \
        return res; \
    } while (0)

#else
struct xattr_target { int unused; };
#define WITH_TARGET(get_target, call) return _ENOTSUP
#endif

int_t sys_setxattr(addr_t path, addr_t name, addr_t value, qword_t size, int_t flags) {
    STRACE("setxattr(%#llx, %#llx, %#llx, %lld, %#x)", (long long) path, (long long) name, (long long) value, (long long) size, flags);
    WITH_TARGET(target_path(path, true, &target), do_setxattr(&target, name, value, size, flags));
}
int_t sys_lsetxattr(addr_t path, addr_t name, addr_t value, qword_t size, int_t flags) {
    WITH_TARGET(target_path(path, false, &target), do_setxattr(&target, name, value, size, flags));
}
int_t sys_fsetxattr(fd_t f, addr_t name, addr_t value, qword_t size, int_t flags) {
    WITH_TARGET(target_fd(f, &target), do_setxattr(&target, name, value, size, flags));
}
int_t sys_getxattr(addr_t path, addr_t name, addr_t value, qword_t size) {
    STRACE("getxattr(%#llx, %#llx, %#llx, %lld)", (long long) path, (long long) name, (long long) value, (long long) size);
    WITH_TARGET(target_path(path, true, &target), do_getxattr(&target, name, value, size));
}
int_t sys_lgetxattr(addr_t path, addr_t name, addr_t value, qword_t size) {
    WITH_TARGET(target_path(path, false, &target), do_getxattr(&target, name, value, size));
}
int_t sys_fgetxattr(fd_t f, addr_t name, addr_t value, qword_t size) {
    WITH_TARGET(target_fd(f, &target), do_getxattr(&target, name, value, size));
}
int_t sys_listxattr(addr_t path, addr_t list, qword_t size) {
    STRACE("listxattr(%#llx, %#llx, %lld)", (long long) path, (long long) list, (long long) size);
    WITH_TARGET(target_path(path, true, &target), do_listxattr(&target, list, size));
}
int_t sys_llistxattr(addr_t path, addr_t list, qword_t size) {
    WITH_TARGET(target_path(path, false, &target), do_listxattr(&target, list, size));
}
int_t sys_flistxattr(fd_t f, addr_t list, qword_t size) {
    WITH_TARGET(target_fd(f, &target), do_listxattr(&target, list, size));
}
int_t sys_removexattr(addr_t path, addr_t name) {
    STRACE("removexattr(%#llx, %#llx)", (long long) path, (long long) name);
    WITH_TARGET(target_path(path, true, &target), do_removexattr(&target, name));
}
int_t sys_lremovexattr(addr_t path, addr_t name) {
    WITH_TARGET(target_path(path, false, &target), do_removexattr(&target, name));
}
int_t sys_fremovexattr(fd_t f, addr_t name) {
    WITH_TARGET(target_fd(f, &target), do_removexattr(&target, name));
}
