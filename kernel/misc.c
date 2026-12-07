#include <string.h>
#include "kernel/calls.h"
#include "kernel/seccomp.h"

#define PRCTL_GET_DUMPABLE_ 3
#define PRCTL_SET_DUMPABLE_ 4
#define PRCTL_SET_KEEPCAPS_ 8
#define PRCTL_SET_NAME_ 15
#define PRCTL_SET_SECCOMP_ 22
#define SECCOMP_MODE_FILTER_ 2
#define PRCTL_SET_NO_NEW_PRIVS_ 38
#define PRCTL_GET_NO_NEW_PRIVS_ 39

int_t sys_prctl(dword_t option, uint_t arg2, uint_t arg3, uint_t arg4, uint_t arg5) {
    switch (option) {
        case PRCTL_SET_DUMPABLE_:
            STRACE("prctl(PRCTL_SET_DUMPABLE, %d)", arg2);
            if (arg2 > 1)
                return _EINVAL;
            // There are no core dumps, and a process can only be traced if it asks for
            // it, so there's nothing to prevent.
            current->undumpable = !arg2;
            return 0;
        case PRCTL_GET_DUMPABLE_:
            STRACE("prctl(PRCTL_GET_DUMPABLE)");
            return !current->undumpable;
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
        case PRCTL_SET_SECCOMP_:
            STRACE("prctl(PRCTL_SET_SECCOMP, %d, %#x)", arg2, arg3);
            if (arg2 != SECCOMP_MODE_FILTER_)
                return _EINVAL;
            return seccomp_add_filter(arg3);
        case PRCTL_SET_NO_NEW_PRIVS_:
            STRACE("prctl(PRCTL_SET_NO_NEW_PRIVS, %d)", arg2);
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
