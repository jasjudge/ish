// Tests for system calls from Linux 4.20 and 5.x. Compile and run this inside Shellix:
// gcc -o linux5 linux5.c && ./linux5
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/mman.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int tests, failures;
#define CHECK(x) do { tests++; if (!(x)) { failures++; printf("FAILED line %d: %s (errno %d %s)\n", __LINE__, #x, errno, strerror(errno)); } } while (0)
#define ERR(x, e) do { errno = 0; long r_ = (long) (x); tests++; if (r_ != -1 || errno != (e)) { failures++; printf("FAILED line %d: %s = %ld, errno %d %s, expected %s\n", __LINE__, #x, r_, errno, strerror(errno), #e); } } while (0)

static long ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000 + t.tv_nsec / 1000000; }

struct how { uint64_t flags, mode, resolve; };
static int openat2_(int at, const char *path, uint64_t flags, uint64_t mode, uint64_t resolve) {
    struct how how = {flags, mode, resolve};
    return syscall(437, at, path, &how, sizeof(how));
}
enum { NO_XDEV = 1, NO_MAGICLINKS = 2, NO_SYMLINKS = 4, BENEATH = 8, IN_ROOT = 16, CACHED = 32 };
static int reads(int fd, const char *want) {
    char buf[100] = "";
    if (fd < 0) return 0;
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    return n == (ssize_t) strlen(want) && strcmp(buf, want) == 0;
}
static void put(const char *path, const char *text) { int fd = open(path, O_CREAT|O_WRONLY|O_TRUNC, 0644); CHECK(write(fd, text, strlen(text)) >= 0); close(fd); }

static void test_memfd(void) {
    int fd = syscall(SYS_memfd_create, "test", MFD_CLOEXEC|MFD_ALLOW_SEALING);
    CHECK(fd >= 0);
    CHECK(fcntl(fd, F_GETFD) == FD_CLOEXEC);
    struct stat st;
    CHECK(fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size == 0 && st.st_nlink == 0);
    CHECK(ftruncate(fd, 100000) == 0 && fstat(fd, &st) == 0 && st.st_size == 100000);
    char *a = mmap(NULL, 100000, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(a != MAP_FAILED);
    pid_t pid = fork();
    if (pid == 0) { strcpy(a + 70000, "from the child"); _exit(0); }
    waitpid(pid, NULL, 0);
    CHECK(strcmp(a + 70000, "from the child") == 0);
    char buf[20] = "";
    CHECK(pread(fd, buf, 14, 70000) == 14 && memcmp(buf, "from the child", 14) == 0);
    CHECK(fcntl(fd, F_GET_SEALS) == 0);
    CHECK(fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK|F_SEAL_GROW) == 0);
    ERR(ftruncate(fd, 50), EPERM);
    ERR(ftruncate(fd, 200000), EPERM);
    CHECK(ftruncate(fd, 100000) == 0);
    munmap(a, 100000);
    CHECK(fcntl(fd, F_ADD_SEALS, F_SEAL_WRITE) == 0);
    ERR(write(fd, "x", 1), EPERM);
    ERR(pwrite(fd, "x", 1, 0), EPERM);
    CHECK(mmap(NULL, 4096, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0) == MAP_FAILED && errno == EPERM);
    a = mmap(NULL, 100000, PROT_READ, MAP_PRIVATE, fd, 0);
    CHECK(a != MAP_FAILED && strcmp(a + 70000, "from the child") == 0);
    CHECK(fcntl(fd, F_ADD_SEALS, F_SEAL_SEAL) == 0);
    ERR(fcntl(fd, F_ADD_SEALS, F_SEAL_WRITE), EPERM);
    CHECK(fcntl(fd, F_GET_SEALS) == (F_SEAL_SEAL|F_SEAL_SHRINK|F_SEAL_GROW|F_SEAL_WRITE));
    close(fd);

    fd = syscall(SYS_memfd_create, "nosealing", 0);
    CHECK(fcntl(fd, F_GET_SEALS) == F_SEAL_SEAL);
    ERR(fcntl(fd, F_ADD_SEALS, F_SEAL_WRITE), EPERM);
    close(fd);
    ERR(syscall(SYS_memfd_create, "x", 0x1000), EINVAL);
    int p[2];
    CHECK(pipe(p) == 0);
    ERR(fcntl(p[0], F_GET_SEALS), EINVAL);

    // run a program from one
    fd = syscall(SYS_memfd_create, "prog", MFD_CLOEXEC);
    int src = open("/bin/busybox", O_RDONLY);
    static char big[65536];
    for (ssize_t n; (n = read(src, big, sizeof(big))) > 0;) CHECK(write(fd, big, n) == n);
    close(src);
    pid = fork();
    if (pid == 0) {
        dup2(p[1], 1);
        char *argv[] = {"echo", "ran from memory", NULL}, *envp[] = {NULL};
        fexecve(fd, argv, envp);
        perror("fexecve");
        _exit(1);
    }
    int status;
    waitpid(pid, &status, 0);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    memset(buf, 0, sizeof(buf));
    CHECK(read(p[0], buf, 16) == 16 && strcmp(buf, "ran from memory\n") == 0);
    close(fd); close(p[0]); close(p[1]);
}

static void *kill_later(void *arg) { usleep(100000); kill(getpid(), (int) (long) arg); return NULL; }
static void *read_signalfd(void *arg) {
    struct signalfd_siginfo si = {};
    CHECK(read((int) (long) arg, &si, sizeof(si)) == sizeof(si));
    return (void *) (long) si.ssi_signo;
}

static void test_signalfd(void) {
    sigset_t mask, old;
    sigemptyset(&mask);
    sigaddset(&mask, SIGUSR1); sigaddset(&mask, SIGCHLD); sigaddset(&mask, SIGRTMIN + 3);
    sigprocmask(SIG_BLOCK, &mask, &old);
    int fd = signalfd(-1, &mask, SFD_NONBLOCK|SFD_CLOEXEC);
    CHECK(fd >= 0);
    struct signalfd_siginfo si[4];
    ERR(read(fd, si, sizeof(si)), EAGAIN);
    ERR(read(fd, si, 10), EINVAL);
    struct pollfd pfd = {fd, POLLIN};
    CHECK(poll(&pfd, 1, 0) == 0);
    kill(getpid(), SIGUSR1);
    kill(getpid(), SIGUSR1); // only counts once
    CHECK(poll(&pfd, 1, 0) == 1 && pfd.revents == POLLIN);
    CHECK(read(fd, si, sizeof(si)) == sizeof(si[0]) && si[0].ssi_signo == SIGUSR1 && si[0].ssi_pid == (uint32_t) getpid() && si[0].ssi_code == SI_USER);
    CHECK(poll(&pfd, 1, 0) == 0);
    kill(getpid(), SIGUSR1); // still works after that
    CHECK(read(fd, si, sizeof(si)) == sizeof(si[0]));
    kill(getpid(), SIGRTMIN + 3); kill(getpid(), SIGRTMIN + 3); // these count twice
    CHECK(read(fd, si, sizeof(si)) == 2 * sizeof(si[0]));
    ERR(read(fd, si, sizeof(si)), EAGAIN);

    // SIGCHLD is ignored by default, but not if it's blocked
    pid_t pid = fork();
    if (pid == 0) { usleep(50000); _exit(7); }
    int ep = epoll_create1(0);
    struct epoll_event ev = {EPOLLIN, {.fd = fd}}, got;
    CHECK(epoll_ctl(ep, EPOLL_CTL_ADD, fd, &ev) == 0);
    long start = ms();
    CHECK(epoll_wait(ep, &got, 1, 3000) == 1);
    CHECK(ms() - start < 1000);
    CHECK(read(fd, si, sizeof(si)) == sizeof(si[0]) && si[0].ssi_signo == SIGCHLD && si[0].ssi_pid == (uint32_t) pid);
    waitpid(pid, NULL, 0);
    close(ep); close(fd);

    // blocking, from the main thread and from another one
    fd = signalfd(-1, &mask, 0);
    pthread_t t;
    pthread_create(&t, NULL, kill_later, (void *) SIGUSR1);
    start = ms();
    CHECK(read(fd, si, sizeof(si)) == sizeof(si[0]) && ms() - start >= 80 && ms() - start < 1000);
    pthread_join(t, NULL);
    void *sig;
    pthread_create(&t, NULL, read_signalfd, (void *) (long) fd);
    usleep(100000);
    kill(getpid(), SIGUSR1);
    pthread_join(t, &sig);
    CHECK((long) sig == SIGUSR1);
    // changing the mask
    sigset_t other;
    sigemptyset(&other); sigaddset(&other, SIGRTMIN + 3);
    CHECK(signalfd(fd, &other, 0) == fd);
    kill(getpid(), SIGUSR1);
    pfd.fd = fd;
    CHECK(poll(&pfd, 1, 0) == 0);
    CHECK(signalfd(fd, &mask, 0) == fd);
    CHECK(poll(&pfd, 1, 0) == 1);
    CHECK(read(fd, si, sizeof(si)) == sizeof(si[0]));
    ERR(signalfd(0, &mask, 0), EINVAL);
    close(fd);

    // sigtimedwait, twice
    struct timespec ts = {1};
    for (int i = 0; i < 2; i++) {
        kill(getpid(), SIGUSR1);
        CHECK(sigtimedwait(&mask, NULL, &ts) == SIGUSR1);
    }
    sigprocmask(SIG_SETMASK, &old, NULL);
}

static void test_epoll_pwait2(void) {
    int ep = epoll_create1(0);
    struct epoll_event ev;
    struct timespec ts = {0, 30000000};
    long start = ms();
    CHECK(syscall(441, ep, &ev, 1, &ts, NULL, 0) == 0);
    CHECK(ms() - start >= 29 && ms() - start < 500);
    ts = (struct timespec) {0, 0};
    CHECK(syscall(441, ep, &ev, 1, &ts, NULL, 0) == 0);
    ts.tv_nsec = 2000000000;
    ERR(syscall(441, ep, &ev, 1, &ts, NULL, 0), EINVAL);
    int p[2];
    CHECK(pipe(p) == 0);
    struct epoll_event add = {EPOLLIN, {.u64 = 0x123456789abcdef}};
    epoll_ctl(ep, EPOLL_CTL_ADD, p[0], &add);
    CHECK(write(p[1], "x", 1) == 1);
    CHECK(syscall(441, ep, &ev, 1, NULL, NULL, 0) == 1 && ev.data.u64 == 0x123456789abcdef);
    close(ep); close(p[0]); close(p[1]);
}

static void test_pidfd(void) {
    int sv[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    pid_t pid = fork();
    if (pid == 0) {
        int fd = open("/etc/hostname", O_RDONLY);
        int p[2];
        (void) !pipe(p);
        (void) !write(p[1], "secret", 6);
        close(fd);
        (void) !write(sv[1], &p[0], sizeof(int));
        pause();
        _exit(0);
    }
    int remote;
    CHECK(read(sv[0], &remote, sizeof(int)) == sizeof(int));
    int fd = syscall(434, pid, 0);
    CHECK(fd >= 0);
    struct pollfd pfd = {fd, POLLIN};
    CHECK(poll(&pfd, 1, 0) == 0);
    int got = syscall(438, fd, remote, 0);
    char buf[10] = "";
    CHECK(got >= 0 && fcntl(got, F_GETFD) == FD_CLOEXEC && read(got, buf, 6) == 6 && strcmp(buf, "secret") == 0);
    ERR(syscall(438, fd, 1000, 0), EBADF);
    ERR(syscall(438, sv[0], 0, 0), EBADF);
    CHECK(syscall(424, fd, 0, NULL, 0) == 0);
    siginfo_t si;
    memset(&si, 0xff, sizeof(si));
    CHECK(waitid(3, fd, &si, WEXITED|WNOHANG) == 0 && si.si_pid == 0);
    CHECK(syscall(424, fd, SIGTERM, NULL, 0) == 0);
    CHECK(poll(&pfd, 1, 2000) == 1);
    CHECK(waitid(3, fd, &si, WEXITED) == 0 && si.si_pid == pid && si.si_code == CLD_KILLED && si.si_status == SIGTERM);
    ERR(syscall(424, fd, SIGTERM, NULL, 0), ESRCH);
    ERR(syscall(424, sv[0], 0, NULL, 0), EBADF);
    close(fd); close(got); close(sv[0]); close(sv[1]);

    // for a process that has already exited
    pid = fork();
    if (pid == 0) _exit(0);
    usleep(100000);
    fd = syscall(434, pid, 0);
    pfd.fd = fd;
    CHECK(fd >= 0 && poll(&pfd, 1, 0) == 1);
    close(fd);
    waitpid(pid, NULL, 0);

    // clone3 with CLONE_PIDFD
    struct { uint64_t flags, pidfd, child_tid, parent_tid, exit_signal, stack, stack_size, tls; } args = {0x1000, (uint64_t) &fd, 0, 0, SIGCHLD};
    fd = -1;
    pid = syscall(435, &args, sizeof(args));
    if (pid == 0) _exit(5);
    CHECK(pid > 0 && fd >= 0 && fcntl(fd, F_GETFD) == FD_CLOEXEC);
    CHECK(waitid(3, fd, &si, WEXITED) == 0 && si.si_pid == pid && si.si_status == 5);
    close(fd);
}

static void test_openat2(void) {
    char dir[] = "/tmp/openat2-XXXXXX", cmd[200];
    CHECK(mkdtemp(dir) != NULL);
    CHECK(chdir(dir) == 0);
    mkdir("root", 0755); mkdir("root/sub", 0755);
    put("outside", "outside"); put("root/file", "file"); put("root/sub/deep", "deep");
    CHECK(symlink("file", "root/link") == 0);
    CHECK(symlink("../outside", "root/escape") == 0);
    CHECK(symlink("/file", "root/absolute") == 0);
    CHECK(symlink("sub/../link", "root/chain") == 0);
    CHECK(symlink("sub", "root/dirlink") == 0);
    CHECK(symlink("loop", "root/loop") == 0);
    int root = open("root", O_RDONLY|O_DIRECTORY);

    CHECK(reads(openat2_(root, "file", O_RDONLY, 0, 0), "file"));
    CHECK(reads(openat2_(root, "../outside", O_RDONLY, 0, 0), "outside"));
    CHECK(reads(openat2_(root, "file", O_RDONLY, 0, BENEATH), "file"));
    CHECK(reads(openat2_(root, "sub/../chain", O_RDONLY, 0, BENEATH), "file"));
    CHECK(reads(openat2_(root, "dirlink/deep", O_RDONLY, 0, BENEATH), "deep"));
    ERR(openat2_(root, "../outside", O_RDONLY, 0, BENEATH), EXDEV);
    ERR(openat2_(root, "sub/../../outside", O_RDONLY, 0, BENEATH), EXDEV);
    ERR(openat2_(root, "escape", O_RDONLY, 0, BENEATH), EXDEV);
    ERR(openat2_(root, "absolute", O_RDONLY, 0, BENEATH), EXDEV);
    ERR(openat2_(root, "/etc/passwd", O_RDONLY, 0, BENEATH), EXDEV);
    CHECK(reads(openat2_(root, "absolute", O_RDONLY, 0, IN_ROOT), "file"));
    CHECK(reads(openat2_(root, "/file", O_RDONLY, 0, IN_ROOT), "file"));
    CHECK(reads(openat2_(root, "../../../file", O_RDONLY, 0, IN_ROOT), "file"));
    ERR(openat2_(root, "escape", O_RDONLY, 0, IN_ROOT), ENOENT);
    ERR(openat2_(root, "link", O_RDONLY, 0, NO_SYMLINKS), ELOOP);
    ERR(openat2_(root, "dirlink/deep", O_RDONLY, 0, NO_SYMLINKS), ELOOP);
    CHECK(reads(openat2_(root, "../outside", O_RDONLY, 0, NO_SYMLINKS), "outside"));
    ERR(openat2_(root, "loop", O_RDONLY, 0, BENEATH), ELOOP);
    ERR(openat2_(root, "link", O_RDONLY|O_NOFOLLOW, 0, BENEATH), ELOOP);
    ERR(openat2_(root, "missing/file", O_RDONLY, 0, BENEATH), ENOENT);
    ERR(openat2_(root, "/proc/self/fd/0", O_RDONLY, 0, NO_MAGICLINKS), ELOOP);
    ERR(openat2_(root, "/proc/version", O_RDONLY, 0, NO_XDEV), EXDEV);
    CHECK(reads(openat2_(root, "file", O_RDONLY, 0, NO_XDEV), "file"));
    int fd = openat2_(root, "sub/new", O_CREAT|O_WRONLY|O_CLOEXEC, 0600, BENEATH);
    struct stat st;
    CHECK(fd >= 0 && fcntl(fd, F_GETFD) == FD_CLOEXEC && stat("root/sub/new", &st) == 0 && (st.st_mode & 0777) == 0600);
    close(fd);
    CHECK(reads(openat2_(AT_FDCWD, "root/chain", O_RDONLY, 0, BENEATH), "file"));
    fd = openat2_(root, ".", O_RDONLY|O_DIRECTORY, 0, BENEATH);
    CHECK(fd >= 0);
    close(fd);
    ERR(openat2_(root, "file", O_RDONLY, 0644, 0), EINVAL);
    ERR(openat2_(root, "file", O_RDONLY, 0, 0x100), EINVAL);
    ERR(openat2_(root, "file", O_RDONLY, 0, BENEATH|IN_ROOT), EINVAL);
    ERR(openat2_(root, "file", O_RDONLY, 0, CACHED), EAGAIN);
    struct { struct how how; uint64_t extra; } bigger = {};
    fd = syscall(437, root, "file", &bigger, sizeof(bigger));
    CHECK(reads(fd, "file"));
    bigger.extra = 1;
    ERR(syscall(437, root, "file", &bigger, sizeof(bigger)), E2BIG);
    ERR(syscall(437, root, "file", &bigger, 8), EINVAL);

    // fchmodat2
    CHECK(syscall(452, root, "file", 0640, 0) == 0 && stat("root/file", &st) == 0 && (st.st_mode & 0777) == 0640);
    CHECK(syscall(452, root, "file", 0600, AT_SYMLINK_NOFOLLOW) == 0 && stat("root/file", &st) == 0 && (st.st_mode & 0777) == 0600);
    ERR(syscall(452, root, "link", 0600, AT_SYMLINK_NOFOLLOW), EOPNOTSUPP);
    CHECK(syscall(452, root, "", 0700, AT_EMPTY_PATH) == 0 && stat("root", &st) == 0 && (st.st_mode & 0777) == 0700);
    ERR(syscall(452, root, "file", 0600, 0x40000), EINVAL);
    close(root);
    CHECK(chdir("/") == 0);
    snprintf(cmd, sizeof(cmd), "rm -rf %s", dir);
    CHECK(system(cmd) == 0);
}

int main(void) {
    alarm(60);
    unsigned cpu = 99999, node = 99999;
    CHECK(syscall(SYS_getcpu, &cpu, &node, NULL) == 0 && cpu < 1000 && node == 0);
    test_memfd();
    test_signalfd();
    test_epoll_pwait2();
    test_pidfd();
    test_openat2();
    printf("%d of %d failed\n", failures, tests);
    return failures != 0;
}
