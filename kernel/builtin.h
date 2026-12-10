#ifndef KERNEL_BUILTIN_H
#define KERNEL_BUILTIN_H

#include <stddef.h>

// Some of the commands in busybox are also built into Shellix, because they're a lot faster
// that way. This gets called at the end of a successful execve. If the new program is one
// of those commands, and it's used in a way that's supported, do what it would have done
// and exit. Otherwise return, and the program runs normally.
// Programs started with SHELLIX_BUILTINS=0 in their environment always run normally.
void builtin_exec(const char *file, size_t argc, char *argv, char *envp);

#endif
