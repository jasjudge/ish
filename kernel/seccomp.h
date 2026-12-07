#ifndef KERNEL_SECCOMP_H
#define KERNEL_SECCOMP_H

#include "misc.h"

// Filters programs use to limit which system calls they and their children can make
struct seccomp_filter;

void seccomp_retain(struct seccomp_filter *filter);
void seccomp_release(struct seccomp_filter *filter);

int_t seccomp_add_filter(addr_t prog_addr);
int_t sys_seccomp(uint_t op, uint_t flags, addr_t args);
// Decides what to do about the system call that's about to happen. Returns false if it
// shouldn't, in which case eax is already set.
bool seccomp_check(void);

#endif
