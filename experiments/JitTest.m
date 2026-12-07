// Tests whether code generated at runtime can run, with help from a debugger. See experiments/jit-helper.py.
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdint.h>
#include <mach/mach.h>
#include <sys/mman.h>
#include <libkern/OSCacheControl.h>
#define OUT(...) do { fprintf(stderr, "JITTEST " __VA_ARGS__); fflush(stderr); } while (0)
extern int csops(pid_t pid, unsigned ops, void *addr, size_t size);
static int debugged(void) { uint32_t f = 0; csops(getpid(), 0, &f, sizeof(f)); return (f & 0x10000000) != 0; }

// x16 = 1: prepare a region, x0 = address (0 to allocate one), x1 = size, returns the address
// x16 = 0: detach
__attribute__((naked, noinline)) static void *jit_prepare(void *addr, size_t size) { __asm__("mov x16, #1\n brk #0xf00d\n ret"); }
__attribute__((naked, noinline)) static void jit_detach(void) { __asm__("mov x16, #0\n brk #0xf00d\n ret"); }

static void put(void *rw, void *rx, uint32_t value) { uint32_t c[] = {0x52800000 | value << 5, 0xd65f03c0}; memcpy(rw, c, sizeof(c)); sys_icache_invalidate(rx, sizeof(c)); } // mov w0, value; ret
static int call(void *p) { return ((int (*)(void)) p)(); }

void jit_test(void) {
    OUT("pid %d, debugged=%d, waiting for debugger\n", getpid(), debugged());
    for (int i = 0; i < 1200 && !debugged(); i++) usleep(100000);
    if (!debugged()) { OUT("no debugger showed up\n"); return; }
    sleep(3);
    size_t size = 64 << 20;
    OUT("debugger attached, asking for %zu MB\n", size >> 20);
    char *rx = jit_prepare(NULL, size);
    OUT("got %p\n", rx);
    if (rx == NULL || (uintptr_t) rx % 16384 != 0) return;
    vm_address_t rw = 0; vm_prot_t cur, max;
    kern_return_t e = vm_remap(mach_task_self(), &rw, size, 0, VM_FLAGS_ANYWHERE, mach_task_self(), (vm_address_t) rx, FALSE, &cur, &max, VM_INHERIT_NONE);
    OUT("second mapping: %d, protection %d/%d\n", e, cur, max);
    e = vm_protect(mach_task_self(), rw, size, FALSE, VM_PROT_READ | VM_PROT_WRITE);
    OUT("make it writable: %d\n", e);
    if (e != 0) return;
    char *w = (char *) rw;
    put(w, rx, 42); OUT("wrote code, running it\n"); OUT("RESULT first function returned %d (want 42)\n", call(rx));
    put(w, rx, 43); OUT("RESULT changed function returned %d (want 43)\n", call(rx));
    put(w + size - 16384, rx + size - 16384, 44); OUT("RESULT last page returned %d (want 44)\n", call(rx + size - 16384));
    int bad = 0; for (int i = 0; i < 20000; i++) { size_t o = ((size_t) i * 7919 % (size / 16384)) * 16384 + (i % 2000) * 8; put(w + o, rx + o, i & 0xffff); bad += call(rx + o) != (i & 0xffff); }
    OUT("RESULT 20000 random functions, %d wrong\n", bad);
    OUT("asking the debugger to leave\n"); jit_detach(); sleep(5);
    OUT("after debugger left, debugged=%d\n", debugged());
    OUT("RESULT old code returned %d (want 44)\n", call(rx + size - 16384));
    put(w + 32768, rx + 32768, 45); OUT("RESULT new code after leaving returned %d (want 45)\n", call(rx + 32768));
    for (int t = 0; t < 4; t++) { sleep(5); put(w + 65536 * (t + 1), rx + 65536 * (t + 1), 50 + t); OUT("RESULT %d s later returned %d (want %d)\n", 5 * (t + 1), call(rx + 65536 * (t + 1)), 50 + t); }
    OUT("DONE\n");
}
