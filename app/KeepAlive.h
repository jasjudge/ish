//
//  KeepAlive.h
//  iSH
//

#include <stddef.h>

// Keeps the app running in the background for a time that the user chooses, with iOS's
// continued processing tasks (iOS 26 and later). Used by /proc/ish/keepalive and the
// keepalive command. Sets the function pointers in fs/proc/ish.h.
void KeepAliveInstall(void);
