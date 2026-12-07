#include <pthread.h>
#include <string.h>
#include <time.h>
#include "emu/cpu.h"
#include "emu/cpuid.h"
#include "emu/tlb.h"

void helper_cpuid(dword_t *a, dword_t *b, dword_t *c, dword_t *d) {
    do_cpuid(a, b, c, d);
}

void helper_rdtsc(struct cpu_state *cpu) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    uint64_t tsc = now.tv_sec * 1000000000l + now.tv_nsec;
    cpu->eax = tsc & 0xffffffff;
    cpu->edx = tsc >> 32;
}

void helper_expand_flags(struct cpu_state *cpu) {
    expand_flags(cpu);
}

void helper_collapse_flags(struct cpu_state *cpu) {
    collapse_flags(cpu);
}

#if defined(__aarch64__)
// Returns false on a page fault.
bool helper_atomic_cmpxchg8b_unaligned(struct cpu_state *cpu, struct tlb *tlb, addr_t addr) {
    uint64_t expected = cpu->eax | (uint64_t) cpu->edx << 32;
    uint64_t desired = cpu->ebx | (uint64_t) cpu->ecx << 32;
    uint64_t old;

    char *ptr = __tlb_write_ptr(tlb, addr);
    if (ptr == NULL)
        return false;

    if ((addr & 15) <= 8) {
        // Fits in 16 aligned bytes, which can be swapped atomically
        unsigned __int128 *whole = (void *) ((uintptr_t) ptr & ~15ul);
        unsigned shift = (addr & 15) * 8;
        unsigned __int128 mask = (unsigned __int128) UINT64_MAX << shift;
        // if this guess is wrong, the first compare and swap returns the real value
        unsigned __int128 seen = 0;
        for (;;) {
            old = (uint64_t) (seen >> shift);
            unsigned __int128 new = seen;
            if (old == expected)
                new = (seen & ~mask) | (unsigned __int128) desired << shift;
            unsigned __int128 actual = __sync_val_compare_and_swap(whole, seen, new);
            if (actual == seen)
                break;
            seen = actual;
        }
    } else {
        // Nothing on ARM can do this atomically. The lock makes it atomic with
        // respect to other cmpxchg8bs on the same address, which is how i386
        // programs do 64-bit atomics. The same address always ends up here.
        static pthread_mutex_t split_lock = PTHREAD_MUTEX_INITIALIZER;
        size_t part1 = sizeof(old);
        char *ptr2 = ptr + part1;
        if (PGOFFSET(addr) > PAGE_SIZE - sizeof(old)) {
            part1 = PAGE_SIZE - PGOFFSET(addr);
            ptr2 = __tlb_write_ptr(tlb, addr + part1);
            if (ptr2 == NULL)
                return false;
        }
        pthread_mutex_lock(&split_lock);
        memcpy(&old, ptr, part1);
        memcpy((char *) &old + part1, ptr2, sizeof(old) - part1);
        if (old == expected) {
            memcpy(ptr, &desired, part1);
            memcpy(ptr2, (char *) &desired + part1, sizeof(old) - part1);
        }
        pthread_mutex_unlock(&split_lock);
    }

    cpu->eax = (dword_t) old;
    cpu->edx = old >> 32;
    cpu->zf_res = 0;
    cpu->zf = old == expected;
    return true;
}
#endif
