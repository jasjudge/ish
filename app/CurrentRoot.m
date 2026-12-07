//
//  CurrentRoot.m
//  iSH
//
//  Created by Theodore Dubois on 11/4/21.
//

#import "CurrentRoot.h"
#include "kernel/calls.h"
#include "fs/path.h"

#ifdef ISH_LINUX
#import "LinuxInterop.h"
#endif

int fs_ish_version;
int fs_ish_apk_version;

#if !ISH_LINUX
static ssize_t read_file(const char *path, char *buf, size_t size) {
    struct fd *fd = generic_open(path, O_RDONLY_, 0);
    if (IS_ERR(fd))
        return PTR_ERR(fd);
    ssize_t n = fd->ops->read(fd, buf, size);
    fd_close(fd);
    if (n == size)
        return _ENAMETOOLONG;
    return n;
}

static ssize_t write_file(const char *path, const char *buf, size_t size) {
    struct fd *fd = generic_open(path, O_WRONLY_|O_CREAT_|O_TRUNC_, 0644);
    if (IS_ERR(fd))
        return PTR_ERR(fd);
    ssize_t n = fd->ops->write(fd, buf, size);
    fd_close(fd);
    return n;
}
static int remove_directory(const char *path) {
    return generic_rmdirat(AT_PWD, path);
}
#else
#define read_file linux_read_file
#define write_file linux_write_file
#define remove_directory linux_remove_directory
#endif

static const char ssh_agent_script[] =
    "# Added by iSH. Starts ssh-agent if it's installed, and uses the same one in every\n"
    "# window. Delete this file if you don't want that.\n"
    "if [ -z \"$SSH_AUTH_SOCK\" ] && command -v ssh-agent >/dev/null 2>&1; then\n"
    "    export SSH_AUTH_SOCK=\"$HOME/.ssh/agent.sock\"\n"
    "    ssh-add -l >/dev/null 2>&1\n"
    "    if [ $? = 2 ]; then\n"
    "        # not running, or left over from before iSH was closed\n"
    "        [ -d \"$HOME/.ssh\" ] || mkdir -m 700 \"$HOME/.ssh\"\n"
    "        rm -f \"$SSH_AUTH_SOCK\"\n"
    "        ssh-agent -a \"$SSH_AUTH_SOCK\" >/dev/null 2>&1\n"
    "    fi\n"
    "fi\n";

static const char ssh_config[] =
    "# Added by iSH. After you type the passphrase for a key, ssh-agent remembers it until\n"
    "# iSH is closed. Delete this file if you don't want that.\n"
    "AddKeysToAgent yes\n";

// Don't replace something that was already there
static bool write_new_file(const char *path, const char *contents) {
    char buf[1];
    if (read_file(path, buf, sizeof(buf)) != _ENOENT)
        return true;
    return write_file(path, contents, strlen(contents)) >= 0;
}

// Adds a script to start ssh-agent in login shells, and makes ssh add keys to it. Each
// of these only happens once, so that changing or deleting the files works.
// /ish/ssh-agent is how many of them have been done.
static void FsInstallSshAgent(void) {
    char buf[10] = {};
    int version = 0;
    if (read_file("/ish/ssh-agent", buf, sizeof(buf) - 1) > 0)
        version = atoi(buf);
    if (version >= 2)
        return;

    if (version < 1 && !write_new_file("/etc/profile.d/ssh-agent.sh", ssh_agent_script))
        return;
#if !ISH_LINUX
    // ssh might not be installed yet
    generic_mkdirat(AT_PWD, "/etc/ssh", 0755);
    generic_mkdirat(AT_PWD, "/etc/ssh/ssh_config.d", 0755);
#endif
    if (!write_new_file("/etc/ssh/ssh_config.d/ish.conf", ssh_config))
        return;
    write_file("/ish/ssh-agent", "2\n", 2);
}

static const char la_script[] =
    "#!/bin/sh\n"
    "# Added by iSH\n"
    "exec ls -a \"$@\"\n";

// Adds the la command. This only happens once, so that changing or deleting it works.
static void FsInstallCommands(void) {
#if !ISH_LINUX
    char buf[10];
    if (read_file("/ish/commands", buf, sizeof(buf)) != _ENOENT)
        return;
    generic_mkdirat(AT_PWD, "/usr/local", 0755);
    generic_mkdirat(AT_PWD, "/usr/local/bin", 0755);
    if (read_file("/usr/local/bin/la", buf, sizeof(buf)) == _ENOENT) {
        if (write_file("/usr/local/bin/la", la_script, strlen(la_script)) < 0)
            return;
        generic_setattrat(AT_PWD, "/usr/local/bin/la", make_attr(mode, 0755), true);
    }
    write_file("/ish/commands", "1\n", 2);
#endif
}

void FsInitialize(void) {
    // /ish/version is the last ish version that opened this root. Used to migrate the filesystem.
    char buf[1000];
    ssize_t n = read_file("/ish/version", buf, sizeof(buf));
    if (n >= 0) {
        NSString *currentVersion = NSBundle.mainBundle.infoDictionary[(__bridge NSString *) kCFBundleVersionKey];
        NSString *currentVersionFile = [NSString stringWithFormat:@"%@\n", currentVersion];

        NSString *version = [[NSString alloc] initWithBytesNoCopy:buf length:n encoding:NSUTF8StringEncoding freeWhenDone:NO];
        version = [version stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
        fs_ish_version = version.intValue;

        version = nil;

        n = read_file("/ish/apk-version", buf, sizeof(buf));
        if (n >= 0) {
            NSString *version = [[NSString alloc] initWithBytesNoCopy:buf length:n encoding:NSUTF8StringEncoding freeWhenDone:NO];
            version = [version stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
            fs_ish_apk_version = version.intValue;
        }

        FsInstallSshAgent();
        FsInstallCommands();

        // If no newer value for CURRENT_APK_VERSION, do silent update.
        if (fs_ish_apk_version >= CURRENT_APK_VERSION)
            FsUpdateRepositories();

        if (currentVersion.intValue > fs_ish_version) {
            fs_ish_version = currentVersion.intValue;
            write_file("/ish/version", currentVersionFile.UTF8String, [currentVersionFile lengthOfBytesUsingEncoding:NSUTF8StringEncoding]);
        }
    }
}

bool FsIsManaged(void) {
    return fs_ish_version != 0;
}

bool FsNeedsRepositoryUpdate(void) {
    return FsIsManaged() && fs_ish_apk_version < CURRENT_APK_VERSION;
}

void FsUpdateOnlyRepositoriesFile(void) {
    NSURL *repositories = [NSBundle.mainBundle URLForResource:@"repositories" withExtension:@"txt"];
    if (repositories != nil) {
        NSMutableData *repositoriesData = [@"# This file contains repositories managed by iSH. If the /ish directory\n"
                                           @"# exists, iSH uses the metadata stored in it to keep this file up to date (by\n"
                                           @"# overwriting the contents on boot.)\n" dataUsingEncoding:NSUTF8StringEncoding].mutableCopy;
        [repositoriesData appendData:[NSData dataWithContentsOfURL:repositories]];
        write_file("/etc/apk/repositories", repositoriesData.bytes, repositoriesData.length);
    }
}

void FsUpdateRepositories(void) {
    FsUpdateOnlyRepositoriesFile();
    fs_ish_apk_version = CURRENT_APK_VERSION;
    NSString *currentVersionFile = [NSString stringWithFormat:@"%d\n", fs_ish_apk_version];
    write_file("/ish/apk-version", currentVersionFile.UTF8String, [currentVersionFile lengthOfBytesUsingEncoding:NSUTF8StringEncoding]);
    remove_directory("/ish/apk");
    dispatch_async(dispatch_get_main_queue(), ^{
        [NSNotificationCenter.defaultCenter postNotificationName:FsUpdatedNotification object:nil];
    });
}

NSString *const FsUpdatedNotification = @"FsUpdatedNotification";
