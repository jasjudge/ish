#include "util/verbosetrace.h"

// Default OFF: a build that never calls shellix_set_verbose_trace() stays quiet,
// which is the behaviour a shipped app wants.
bool shellix_verbose_trace_enabled = false;

void shellix_set_verbose_trace(bool enabled) {
    shellix_verbose_trace_enabled = enabled;
}
