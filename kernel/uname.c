#include <sys/utsname.h>
#include <string.h>
#include "kernel/calls.h"
#include "kernel/mm.h"
#include "platform/platform.h"

#if __APPLE__
#include <sys/sysctl.h>
#elif __linux__
#include <sys/sysinfo.h>
#endif

#define SYSINFO_DEBUG 0

const char *uname_version = "Shellix";
const char *uname_hostname_override = NULL;

void do_uname(struct uname *uts) {
    struct utsname real_uname;
    uname(&real_uname);
    const char *hostname = real_uname.nodename;
    if (uname_hostname_override)
        hostname = uname_hostname_override;

    memset(uts, 0, sizeof(struct uname));
    strcpy(uts->system, "Linux");
    strcpy(uts->hostname, hostname);
    // Programs can use this to find out which system calls there are. Most of the ones from
    // before this version work. When adding more, see tests/syscalls.
    strcpy(uts->release, "5.10.0-shellix");
    snprintf(uts->version, sizeof(uts->version), "%s %s %s", uname_version, __DATE__, __TIME__);
#if defined(GUEST_ARM64)
    strcpy(uts->arch, "aarch64");
#else
    strcpy(uts->arch, "i686");
#endif
    strcpy(uts->domain, "(none)");
}

dword_t sys_uname(addr_t uts_addr) {
    struct uname uts;
    do_uname(&uts);
    if (user_put(uts_addr, uts))
        return _EFAULT;
    return 0;
}

dword_t sys_sethostname(addr_t UNUSED(hostname_addr), dword_t UNUSED(hostname_len)) {
    return _EPERM;
}

#if __APPLE__
static uint64_t get_total_ram() {
    uint64_t total_ram = 0;
    size_t len = sizeof(total_ram);
    sysctlbyname("hw.memsize", &total_ram, &len, NULL, 0);
    return total_ram;
}
static void sysinfo_specific(struct sys_info *info) {
    uint64_t total_ram = get_total_ram();
#if defined(GUEST_ARM64)
    info->mem_unit = 1;
    uint64_t limit, available;
    if (ish_get_memory_status(&limit, &available)) {
        // The same as in /proc/meminfo
        info->totalram = limit;
        info->freeram = available;
    } else {
        info->totalram = total_ram;
        info->freeram = total_ram / 2;
    }
#else
    // For x86, scale down to 32-bit with mem_unit
    if (total_ram > UINT32_MAX) {
        info->mem_unit = (uint32_t)(total_ram / UINT32_MAX) + 1;
        info->totalram = (uint32_t)(total_ram / info->mem_unit);
    } else {
        info->mem_unit = 1;
        info->totalram = (uint32_t)total_ram;
    }
#endif
}
#elif __linux__
static void sysinfo_specific(struct sys_info *info) {
    struct sysinfo host_info;
    sysinfo(&host_info);
    info->totalram = host_info.totalram;
    info->freeram = host_info.freeram;
    info->sharedram = host_info.sharedram;
    info->totalswap = host_info.totalswap;
    info->freeswap = host_info.freeswap;
    info->procs = host_info.procs;
    info->totalhigh = host_info.totalhigh;
    info->freehigh = host_info.freehigh;
    info->mem_unit = host_info.mem_unit;
}
#endif

dword_t sys_sysinfo(addr_t info_addr) {
    struct sys_info info = {0};
    struct uptime_info uptime = get_uptime();
    info.uptime = uptime.uptime_ticks;
    info.loads[0] = uptime.load_1m;
    info.loads[1] = uptime.load_5m;
    info.loads[2] = uptime.load_15m;
    sysinfo_specific(&info);

    if (user_put(info_addr, info))
        return _EFAULT;
    return 0;
}
