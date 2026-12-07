#include <stdlib.h>
#include <string.h>
#include "kernel/calls.h"
#include "kernel/init.h"
#include "kernel/task.h"
#include "asbestos/jit.h"
#include "xX_main_Xx.h"
#if __APPLE__
#include "fs/videoenc.h"
#endif

static void print_jit_stats(void) {
    fprintf(stderr, "jit: %lu blocks, %lu runs, %.1f instructions per run, %.0f%% of words, %zu KB\n", jit_stats.blocks, jit_stats.runs, (double) jit_stats.ops / jit_stats.runs, 100. * jit_stats.words_jitted / jit_stats.words, jit_stats.used / 1024);
}

int main(int argc, char *const argv[]) {
    char envp[100] = {0};
    if (getenv("TERM"))
        strcpy(envp, getenv("TERM") - strlen("TERM") - 1);
    int err = xX_main_Xx(argc, argv, envp);
    if (err < 0) {
        fprintf(stderr, "xX_main_Xx: %s\n", strerror(-err));
        return err;
    }
    if (getenv("ISH_RECORD"))
        jit_record(getenv("ISH_RECORD"));
    if (getenv("ISH_JIT") && !jit_init_self(64 << 20))
        fprintf(stderr, "couldn't enable the jit\n");
    if (getenv("ISH_JIT_STATS"))
        atexit(print_jit_stats);
    create_some_device_nodes();
#if __APPLE__
    videoenc_init();
#endif
    do_mount(&procfs, "proc", "/proc", "", 0);
    do_mount(&devptsfs, "devpts", "/dev/pts", "", 0);
    task_run_current();
}
