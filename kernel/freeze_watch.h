#ifndef KERNEL_FREEZE_WATCH_H
#define KERNEL_FREEZE_WATCH_H
// [T-shellix-freeze-watch] Detects a guest that has stopped making progress.
//
// Field case 2026-10-13 (Minis 1.16 (1), iPhone18,2): from 18:32 the guest
// made no fork and no syscall for 30 minutes. Shell commands waited for a
// spawn that never returned, and the user tapped Stop eleven times before
// swiping the app away. Every host log kept running; none said the guest had
// stopped.
//
// Pure and header-only: the host sampler ([CPUTop], every 10 s) feeds it
// lock-free counters, and tests/regress/regress_freeze_watch.c includes this
// same header. Nothing here takes a lock or touches kernel state - a frozen
// guest may be frozen precisely because a kernel lock is held.
//
// A quiet guest is not a frozen one: `sleep 600` makes no fork, no syscall
// and uses no CPU for ten minutes. What a quiet but healthy kernel never does
// is leave a host spawn request unanswered - creating a process takes
// milliseconds - so "frozen" needs both: no progress for SHELLIX_FREEZE_ENTER_S,
// and a spawn the host has been waiting on for at least
// SHELLIX_FREEZE_SPAWN_MIN_S.
#include <stdint.h>

/// No fork and no syscall for this long (with a spawn waiting) = frozen.
/// About 3 minutes: well past any normal spawn, short enough to be in the
/// log before a user gives up (the 10-13 user swiped after ~30 min).
#define SHELLIX_FREEZE_ENTER_S 180
/// While frozen, one reminder line this often instead of one per sample.
#define SHELLIX_FREEZE_REMIND_S 300
/// A spawn pending for less than this is not yet evidence.
#define SHELLIX_FREEZE_SPAWN_MIN_S 30
/// Consecutive samples with no progress needed as well as the time. A
/// suspended app takes no samples, so the first one after it resumes can
/// see minutes of "no progress" that the guest simply was not allowed to
/// make; requiring several observed samples (about a minute at the 10 s
/// cadence) keeps that from reading as a freeze.
#define SHELLIX_FREEZE_MIN_QUIET_SAMPLES 6

struct shellix_freeze_sample {
    uint64_t now_ns;                 // monotonic
    uint64_t forks;                  // shellix_guest_forks
    uint64_t syscalls;               // shellix_guest_syscalls
    int64_t live_procs;              // shellix_live_guest_procs
    uint64_t spawn_pending_since_ns; // 0 = no host spawn waiting
};

enum shellix_freeze_event {
    SHELLIX_FREEZE_NONE = 0,
    SHELLIX_FREEZE_ENTERED,              // log once
    SHELLIX_FREEZE_STILL,                // reminder (every SHELLIX_FREEZE_REMIND_S)
    SHELLIX_FREEZE_RECOVERED,            // progress resumed after a freeze
};

struct shellix_freeze_watch {
    int have_prev;
    uint64_t prev_forks, prev_syscalls;
    uint64_t last_progress_ns;
    unsigned quiet_samples;
    int frozen;
    uint64_t last_report_ns;
};

static inline void shellix_freeze_watch_init(struct shellix_freeze_watch *w) {
    *w = (struct shellix_freeze_watch) {0};
}

static inline enum shellix_freeze_event shellix_freeze_watch_step(struct shellix_freeze_watch *w,
                                                          struct shellix_freeze_sample s) {
    if (!w->have_prev) {
        w->have_prev = 1;
        w->prev_forks = s.forks;
        w->prev_syscalls = s.syscalls;
        w->last_progress_ns = s.now_ns;
        return SHELLIX_FREEZE_NONE;
    }
    // Any change counts, including a counter going backwards (a reset).
    int progressed = s.forks != w->prev_forks || s.syscalls != w->prev_syscalls || s.live_procs <= 0;
    w->prev_forks = s.forks;
    w->prev_syscalls = s.syscalls;
    if (progressed) {
        w->last_progress_ns = s.now_ns;
        w->quiet_samples = 0;
        if (w->frozen) {
            w->frozen = 0;
            return SHELLIX_FREEZE_RECOVERED;
        }
        return SHELLIX_FREEZE_NONE;
    }
    w->quiet_samples++;
    if (w->frozen) {
        if (s.now_ns - w->last_report_ns >= (uint64_t)SHELLIX_FREEZE_REMIND_S * 1000000000ULL) {
            w->last_report_ns = s.now_ns;
            return SHELLIX_FREEZE_STILL;
        }
        return SHELLIX_FREEZE_NONE;
    }
    uint64_t quiet_ns = s.now_ns - w->last_progress_ns;
    int spawn_waiting = s.spawn_pending_since_ns != 0 && s.now_ns > s.spawn_pending_since_ns
        && s.now_ns - s.spawn_pending_since_ns >= (uint64_t)SHELLIX_FREEZE_SPAWN_MIN_S * 1000000000ULL;
    if (quiet_ns >= (uint64_t)SHELLIX_FREEZE_ENTER_S * 1000000000ULL && spawn_waiting
        && w->quiet_samples >= SHELLIX_FREEZE_MIN_QUIET_SAMPLES) {
        w->frozen = 1;
        w->last_report_ns = s.now_ns;
        return SHELLIX_FREEZE_ENTERED;
    }
    return SHELLIX_FREEZE_NONE;
}

/// Seconds since the guest last made progress, while frozen; 0 otherwise.
static inline uint64_t shellix_freeze_watch_frozen_for_s(const struct shellix_freeze_watch *w, uint64_t now_ns) {
    if (!w->frozen || now_ns < w->last_progress_ns) return 0;
    return (now_ns - w->last_progress_ns) / 1000000000ULL;
}

#endif
