// N17: Apple os_signpost instrumentation, lightweight wrapper.
//
// We deliberately *do not* include <os/signpost.h> here because it
// pulls in <os/base.h> which uses clang-specific attributes that don't
// agree with the codebase's gnu11 + warning settings.  Instead we
// expose minimal void* / uint64_t typed wrappers; the implementation
// in signpost.c keeps the Apple headers contained.
//
// Macros expand to nothing when SHELLIX_OS_SIGNPOST is undefined.
//
// To enable: meson setup -Dc_args="-DSHELLIX_OS_SIGNPOST=1 -fblocks"

#ifndef SHELLIX_SIGNPOST_H
#define SHELLIX_SIGNPOST_H

#include <stdint.h>

#ifdef SHELLIX_OS_SIGNPOST

void shellix_signpost_init(void);

// Categories. We expose them as small ints so headers don't need to
// pull in <os/log.h>.
enum shellix_sp_cat {
    SHELLIX_SP_CAT_EXEC = 0,
    SHELLIX_SP_CAT_JIT,
    SHELLIX_SP_CAT_FS,
    SHELLIX_SP_CAT_SYSCALL,
    SHELLIX_SP_CAT_TLB,
    SHELLIX_SP_CAT_COUNT
};

uint64_t shellix_signpost_begin(int cat, const char *name);
void shellix_signpost_end(int cat, const char *name, uint64_t spid);
void shellix_signpost_event(int cat, const char *name, const char *msg);

// Per-category macros — direct, no token-paste indirection.
#define SHELLIX_SIGNPOST_SCOPE_BEGIN(category, name, id_var) \
    uint64_t id_var = shellix_signpost_begin(_SHELLIX_SP_##category, name)
#define SHELLIX_SIGNPOST_SCOPE_END(category, name, id_var) \
    shellix_signpost_end(_SHELLIX_SP_##category, name, id_var)
#define SHELLIX_SIGNPOST_EVENT(category, name, fmt, ...) \
    shellix_signpost_event(_SHELLIX_SP_##category, name, "")

#define _SHELLIX_SP_exec    SHELLIX_SP_CAT_EXEC
#define _SHELLIX_SP_jit     SHELLIX_SP_CAT_JIT
#define _SHELLIX_SP_fs      SHELLIX_SP_CAT_FS
#define _SHELLIX_SP_syscall SHELLIX_SP_CAT_SYSCALL
#define _SHELLIX_SP_tlb     SHELLIX_SP_CAT_TLB

#else

#define SHELLIX_SIGNPOST_SCOPE_BEGIN(category, name, id_var) ((void)0)
#define SHELLIX_SIGNPOST_SCOPE_END(category, name, id_var) ((void)0)
#define SHELLIX_SIGNPOST_EVENT(category, name, fmt, ...) ((void)0)
static inline void shellix_signpost_init(void) {}

#endif

#endif // SHELLIX_SIGNPOST_H
