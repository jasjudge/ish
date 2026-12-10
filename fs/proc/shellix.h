#include <stddef.h>
#include <stdbool.h>

struct user_default_key {
    char *name;
    char *underlying_name;
};

extern char **(*get_all_defaults_keys)(void);
extern char *(*get_friendly_name)(const char *name);
extern char *(*get_underlying_name)(const char *name);
extern bool (*get_user_default)(const char *name, char **buffer, size_t *size);
extern bool (*set_user_default)(const char *name, char *buffer, size_t size);
extern bool (*remove_user_default)(const char *name);
extern char *(*get_documents_directory)(void);
// For /proc/ish/keepalive, set by the app (app/KeepAlive.m). Writing a number of seconds starts
// it, and writing "stop" stops it. Returns 0, -1 for something it doesn't understand, or -2
// when it isn't available.
extern int (*proc_shellix_keepalive_control)(const char *data, size_t size);
extern void (*proc_shellix_keepalive_describe)(char *buf, size_t size);
