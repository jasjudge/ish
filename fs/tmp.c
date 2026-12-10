// tmpfs: a filesystem that's empty when it's mounted and gone when it's
// unmounted.
//
// It's kept in a new folder in the app's temporary folder instead of in
// memory, because iOS closes apps that use too much memory. The folder is a
// fakefs, like the root filesystem, so owners, permissions, devices and links
// work the same way. The folder is deleted when the tmpfs is unmounted, and
// leftovers from an app that was closed are deleted at the next mount. The
// fs_ops are in fs/fake.c, next to the fakefs ones they share.
#include <dirent.h>
#include <errno.h>
#include <ftw.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <sqlite3.h>
#include "kernel/task.h"
#include "kernel/errno.h"
#include "kernel/fs.h"
#include "fs/fake-db.h"
#include "fs/real.h"
#include "util/sync.h"
#include "debug.h"

#define TMPFS_PREFIX "shellix-tmpfs-"

static const char *tmpfs_host_base(void) {
    const char *base = getenv("TMPDIR");
    if (base == NULL || base[0] == '\0')
        base = "/tmp";
    return base;
}

static int remove_entry(const char *path, const struct stat *UNUSED(st), int UNUSED(type), struct FTW *UNUSED(ftw)) {
    remove(path);
    return 0;
}

static void remove_tree(const char *path) {
    nftw(path, remove_entry, 16, FTW_DEPTH | FTW_PHYS);
}

// Deletes the folders of tmpfs mounts from processes that aren't running anymore
static void remove_leftovers(void) {
    static lock_t leftovers_lock = LOCK_INITIALIZER;
    static bool done = false;
    lock(&leftovers_lock);
    if (done) {
        unlock(&leftovers_lock);
        return;
    }
    done = true;
    unlock(&leftovers_lock);

    const char *base = tmpfs_host_base();
    DIR *dir = opendir(base);
    if (dir == NULL)
        return;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (strncmp(entry->d_name, TMPFS_PREFIX, strlen(TMPFS_PREFIX)) != 0)
            continue;
        long pid = strtol(entry->d_name + strlen(TMPFS_PREFIX), NULL, 10);
        if (pid <= 0 || pid == getpid())
            continue;
        if (kill((pid_t) pid, 0) == 0 || errno != ESRCH)
            continue;
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s/%s", base, entry->d_name);
        remove_tree(path);
    }
    closedir(dir);
}

// The options for the top folder, like mode=1777,uid=0,gid=0. Others, like
// size=, are accepted and ignored.
static int parse_options(const char *info, struct shellix_stat *root) {
    char options[MAX_PATH];
    snprintf(options, sizeof(options), "%s", info != NULL ? info : "");
    char *save = NULL;
    for (char *option = strtok_r(options, ",", &save); option != NULL; option = strtok_r(NULL, ",", &save)) {
        char *value = strchr(option, '=');
        if (value == NULL)
            continue;
        *value++ = '\0';
        char *end;
        unsigned long number;
        if (strcmp(option, "mode") == 0) {
            number = strtoul(value, &end, 8);
            if (*value == '\0' || *end != '\0' || number > 07777)
                return _EINVAL;
            root->mode = S_IFDIR | (uint32_t) number;
        } else if (strcmp(option, "uid") == 0 || strcmp(option, "gid") == 0) {
            number = strtoul(value, &end, 10);
            if (*value == '\0' || *end != '\0' || number > UINT32_MAX)
                return _EINVAL;
            if (option[0] == 'u')
                root->uid = (uint32_t) number;
            else
                root->gid = (uint32_t) number;
        }
    }
    return 0;
}

// The same tables as a fakefs made by tools/fakefs.c
static const char *schema =
    "create table meta (id integer unique default 0, db_inode integer);"
    "create table stats (inode integer primary key, stat blob);"
    "create table paths (path blob primary key, inode integer references stats(inode));"
    "create index inode_to_path on paths (inode, path);"
    "pragma user_version=3;";

static int create_db(const char *db_path, struct shellix_stat *root) {
    sqlite3 *db;
    if (sqlite3_open_v2(db_path, &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) != SQLITE_OK) {
        sqlite3_close(db);
        return _EIO;
    }
    int err = _EIO;
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_exec(db, "pragma journal_mode=wal", NULL, NULL, NULL) != SQLITE_OK ||
            sqlite3_exec(db, schema, NULL, NULL, NULL) != SQLITE_OK)
        goto out;
    // The inode of the database, so that fake_db_init doesn't rebuild it
    struct stat db_stat;
    if (stat(db_path, &db_stat) < 0)
        goto out;
    if (sqlite3_prepare_v2(db, "insert into meta (db_inode) values (?)", -1, &stmt, NULL) != SQLITE_OK)
        goto out;
    sqlite3_bind_int64(stmt, 1, (sqlite3_int64) db_stat.st_ino);
    if (sqlite3_step(stmt) != SQLITE_DONE)
        goto out;
    sqlite3_finalize(stmt);
    stmt = NULL;
    if (sqlite3_prepare_v2(db, "insert into stats (stat) values (?)", -1, &stmt, NULL) != SQLITE_OK)
        goto out;
    sqlite3_bind_blob(stmt, 1, root, sizeof(*root), SQLITE_TRANSIENT);
    if (sqlite3_step(stmt) != SQLITE_DONE)
        goto out;
    sqlite3_finalize(stmt);
    stmt = NULL;
    if (sqlite3_prepare_v2(db, "insert into paths values (x'', last_insert_rowid())", -1, &stmt, NULL) != SQLITE_OK)
        goto out;
    if (sqlite3_step(stmt) != SQLITE_DONE)
        goto out;
    err = 0;
out:
    if (stmt != NULL)
        sqlite3_finalize(stmt);
    sqlite3_close(db);
    return err;
}

int tmpfs_mount(struct mount *mount) {
    struct shellix_stat root = {
        .mode = S_IFDIR | 01777,
        .uid = current != NULL ? current->euid : 0,
        .gid = current != NULL ? current->egid : 0,
    };
    int err = parse_options(mount->info, &root);
    if (err < 0)
        return err;

    remove_leftovers();
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/" TMPFS_PREFIX "%d-XXXXXX", tmpfs_host_base(), (int) getpid());
    if (mkdtemp(dir) == NULL)
        return errno_map();

    char data_path[PATH_MAX], db_path[PATH_MAX];
    snprintf(data_path, sizeof(data_path), "%s/data", dir);
    snprintf(db_path, sizeof(db_path), "%s/meta.db", dir);
    err = _EIO;
    if (mkdir(data_path, 0777) < 0)
        goto fail;
    if ((err = create_db(db_path, &root)) < 0)
        goto fail;

    // /proc/mounts shows what it was mounted from, like on Linux
    mount->shown_source = mount->source;
    mount->source = strdup(data_path);
    if ((err = realfs_mount(mount)) < 0)
        goto fail_source;
    if ((err = fake_db_init(&mount->fakefs, db_path, mount->root_fd)) < 0) {
        close(mount->root_fd);
        goto fail_source;
    }
    return 0;

fail_source:
    free((void *) mount->source);
    mount->source = mount->shown_source;
    mount->shown_source = NULL;
fail:
    remove_tree(dir);
    return err;
}

int tmpfs_umount(struct mount *mount) {
    fake_db_deinit(&mount->fakefs);
    close(mount->root_fd);
    // source is the data folder, in the folder of this tmpfs
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", mount->source);
    char *slash = strrchr(dir, '/');
    if (slash != NULL && strcmp(slash, "/data") == 0 && strstr(dir, "/" TMPFS_PREFIX) != NULL) {
        *slash = '\0';
        remove_tree(dir);
    }
    return 0;
}
