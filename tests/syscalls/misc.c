// Tests for the rest of the system calls that musl uses. Compile and run this inside Shellix:
// gcc -o misc misc.c -lpthread && ./misc
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <mqueue.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/fsuid.h>
#include <sys/epoll.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <sys/prctl.h>
#include <sys/ptrace.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/timex.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <time.h>
#include <unistd.h>

static int tests, failures;
#define CHECK(x) do { tests++; if (!(x)) { failures++; printf("FAILED line %d: %s (errno %d %s)\n", __LINE__, #x, errno, strerror(errno)); } } while (0)
#define ERR(x, e) do { errno = 0; long r_ = (long) (x); tests++; if (r_ != -1 || errno != (e)) { failures++; printf("FAILED line %d: %s = %ld, errno %d %s, expected %s\n", __LINE__, #x, r_, errno, strerror(errno), #e); } } while (0)
static long ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000 + t.tv_nsec / 1000000; }
static int child_status(pid_t pid) { int s; waitpid(pid, &s, 0); return WIFEXITED(s) ? WEXITSTATUS(s) : -WTERMSIG(s); }

static int list_has(const char *list, ssize_t size, const char *name) {
    for (const char *p = list; p < list + size; p += strlen(p) + 1) if (strcmp(p, name) == 0) return 1;
    return 0;
}

static void test_xattr(void) {
    char dir[] = "/tmp/xattr-XXXXXX", buf[70000];
    CHECK(mkdtemp(dir) && chdir(dir) == 0);
    int fd = open("file", O_CREAT|O_RDWR, 0644);
    CHECK(symlink("file", "link") == 0 && mkdir("dir", 0755) == 0);
    ERR(getxattr("file", "user.a", buf, sizeof(buf)), ENODATA);
    CHECK(listxattr("file", buf, sizeof(buf)) == 0);
    CHECK(setxattr("file", "user.a", "hello", 5, 0) == 0);
    CHECK(getxattr("file", "user.a", NULL, 0) == 5);
    CHECK(getxattr("link", "user.a", buf, sizeof(buf)) == 5 && memcmp(buf, "hello", 5) == 0);
    CHECK(fgetxattr(fd, "user.a", buf, 5) == 5);
    ERR(getxattr("file", "user.a", buf, 3), ERANGE);
    ERR(setxattr("file", "user.a", "x", 1, XATTR_CREATE), EEXIST);
    ERR(setxattr("file", "user.b", "x", 1, XATTR_REPLACE), ENODATA);
    CHECK(fsetxattr(fd, "user.b", "", 0, XATTR_CREATE) == 0 && getxattr("file", "user.b", buf, sizeof(buf)) == 0);
    ssize_t n = listxattr("file", buf, sizeof(buf));
    CHECK(n == 14 && list_has(buf, n, "user.a") && list_has(buf, n, "user.b"));
    CHECK(flistxattr(fd, NULL, 0) == 14);
    ERR(listxattr("file", buf, 10), ERANGE);
    ERR(lsetxattr("link", "user.a", "x", 1, 0), EPERM);
    CHECK(llistxattr("link", buf, sizeof(buf)) == 0);
    CHECK(setxattr("dir", "user.d", "dir", 3, 0) == 0 && getxattr("dir", "user.d", buf, sizeof(buf)) == 3);
    CHECK(removexattr("file", "user.a") == 0);
    ERR(removexattr("file", "user.a"), ENODATA);
    ERR(setxattr("file", "nonsense", "x", 1, 0), ENOTSUP);
    ERR(setxattr("file", "system.posix_acl_access", "x", 1, 0), ENOTSUP);
    ERR(setxattr("missing", "user.a", "x", 1, 0), ENOENT);
    ERR(getxattr("/proc/version", "user.a", buf, 1), ENOTSUP);
    memset(buf, 'z', sizeof(buf));
    ERR(setxattr("file", "user.big", buf, 65537, 0), E2BIG);
    CHECK(setxattr("file", "user.big", buf, 4000, 0) == 0);
    if (geteuid() == 0) {
        CHECK(setxattr("file", "trusted.t", "x", 1, 0) == 0);
        pid_t pid = fork();
        if (pid == 0) {
            (void) !setuid(65534);
            int bad = getxattr("file", "trusted.t", buf, 1) != -1 || setxattr("file", "user.a", "x", 1, 0) != -1 || getxattr("file", "user.big", buf, sizeof(buf)) != 4000;
            _exit(bad);
        }
        CHECK(child_status(pid) == 0);
    }
    close(fd);
    CHECK(chdir("/") == 0);
    char cmd[100];
    sprintf(cmd, "rm -rf %s", dir);
    CHECK(system(cmd) == 0);
}

static volatile int got_signal, got_value, got_code, got_pid;
static void handler(int sig, siginfo_t *si, void *c) { got_signal = sig; got_value = si->si_value.sival_int; got_code = si->si_code; got_pid = si->si_pid; }

static void test_mq(void) {
    mq_unlink("/misc-test");
    struct mq_attr attr = {.mq_maxmsg = 3, .mq_msgsize = 20}, got;
    char buf[100];
    unsigned prio;
    ERR(mq_open("/misc-test", O_RDWR), ENOENT);
    mqd_t q = mq_open("/misc-test", O_CREAT|O_EXCL|O_RDWR|O_NONBLOCK, 0600, &attr);
    CHECK(q >= 0);
    ERR(mq_open("/misc-test", O_CREAT|O_EXCL|O_RDWR, 0600, &attr), EEXIST);
    CHECK(mq_getattr(q, &got) == 0 && got.mq_maxmsg == 3 && got.mq_msgsize == 20 && got.mq_curmsgs == 0 && got.mq_flags == O_NONBLOCK);
    ERR(mq_receive(q, buf, sizeof(buf), &prio), EAGAIN);
    CHECK(mq_send(q, "low", 3, 1) == 0 && mq_send(q, "high", 4, 9) == 0 && mq_send(q, "low2", 4, 1) == 0);
    ERR(mq_send(q, "x", 1, 1), EAGAIN);
    ERR(mq_send(q, buf, 21, 1), EMSGSIZE);
    ERR(mq_receive(q, buf, 10, &prio), EMSGSIZE);
    struct pollfd p = {q, POLLIN|POLLOUT};
    CHECK(poll(&p, 1, 0) == 1 && p.revents == POLLIN);
    CHECK(mq_receive(q, buf, sizeof(buf), &prio) == 4 && prio == 9 && memcmp(buf, "high", 4) == 0);
    CHECK(poll(&p, 1, 0) == 1 && p.revents == (POLLIN|POLLOUT));
    CHECK(mq_receive(q, buf, sizeof(buf), &prio) == 3 && prio == 1 && memcmp(buf, "low", 3) == 0);
    CHECK(mq_receive(q, buf, sizeof(buf), &prio) == 4 && memcmp(buf, "low2", 4) == 0);
    attr.mq_flags = 0;
    CHECK(mq_setattr(q, &attr, NULL) == 0);
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_nsec += 50000000;
    if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
    long start = ms();
    ERR(mq_timedreceive(q, buf, sizeof(buf), &prio, &ts), ETIMEDOUT);
    CHECK(ms() - start >= 40 && ms() - start < 1000);
    pid_t pid = fork();
    if (pid == 0) {
        mqd_t q2 = mq_open("/misc-test", O_WRONLY);
        usleep(50000);
        _exit(mq_send(q2, "child", 5, 0) != 0 || mq_receive(q2, buf, sizeof(buf), &prio) != -1 || errno != EBADF);
    }
    CHECK(mq_receive(q, buf, sizeof(buf), &prio) == 5 && memcmp(buf, "child", 5) == 0 && child_status(pid) == 0);
    // notification
    struct sigaction sa = {.sa_sigaction = handler, .sa_flags = SA_SIGINFO};
    sigaction(SIGUSR2, &sa, NULL);
    struct sigevent ev = {.sigev_notify = SIGEV_SIGNAL, .sigev_signo = SIGUSR2, .sigev_value.sival_int = 77};
    CHECK(mq_notify(q, &ev) == 0);
    ERR(mq_notify(q, &ev), EBUSY);
    got_signal = 0;
    CHECK(mq_send(q, "a", 1, 0) == 0);
    CHECK(got_signal == SIGUSR2 && got_value == 77 && got_code == SI_MESGQ);
    CHECK(mq_notify(q, &ev) == 0 && mq_notify(q, NULL) == 0);
    CHECK(mq_unlink("/misc-test") == 0);
    ERR(mq_unlink("/misc-test"), ENOENT);
    CHECK(mq_receive(q, buf, sizeof(buf), &prio) == 1 && mq_close(q) == 0);
}

static void test_signals(void) {
    struct sigaction sa = {.sa_sigaction = handler, .sa_flags = SA_SIGINFO};
    sigaction(SIGUSR2, &sa, NULL);
    got_signal = 0;
    CHECK(sigqueue(getpid(), SIGUSR2, (union sigval) {.sival_int = 1234}) == 0);
    CHECK(got_signal == SIGUSR2 && got_value == 1234 && got_code == SI_QUEUE && got_pid == getpid());
    siginfo_t si = {.si_code = SI_QUEUE, .si_pid = getpid(), .si_value.sival_int = 99};
    got_signal = 0;
    CHECK(syscall(SYS_rt_tgsigqueueinfo, getpid(), gettid(), SIGUSR2, &si) == 0 && got_signal == SIGUSR2 && got_value == 99);
    ERR(sigqueue(999999, SIGUSR2, (union sigval) {}), ESRCH);

    // parent death signal
    int p[2];
    CHECK(pipe(p) == 0);
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) {
            int sig = 0;
            if (prctl(PR_SET_PDEATHSIG, SIGUSR1) != 0 || prctl(PR_GET_PDEATHSIG, &sig) != 0 || sig != SIGUSR1) _exit(1);
            sigset_t set; sigemptyset(&set); sigaddset(&set, SIGUSR1); sigprocmask(SIG_BLOCK, &set, NULL);
            (void) !write(p[1], "r", 1);
            struct timespec ts = {3};
            char c = sigtimedwait(&set, NULL, &ts) == SIGUSR1 ? 'y' : 'n';
            (void) !write(p[1], &c, 1);
            _exit(0);
        }
        char c;
        (void) !read(p[0], &c, 1);
        _exit(0);
    }
    child_status(pid);
    char c = 0;
    CHECK(read(p[0], &c, 1) == 1 && c == 'y');
    close(p[0]); close(p[1]);
    char name[16];
    CHECK(prctl(PR_SET_NAME, "new name") == 0 && prctl(PR_GET_NAME, name) == 0 && strcmp(name, "new name") == 0);

    struct itimerval it = {.it_value = {10, 0}, .it_interval = {2, 500000}}, old;
    CHECK(getitimer(ITIMER_REAL, &old) == 0);
    struct itimerval saved = old;
    CHECK(setitimer(ITIMER_REAL, &it, NULL) == 0 && getitimer(ITIMER_REAL, &old) == 0);
    CHECK((old.it_value.tv_sec == 9 || old.it_value.tv_sec == 10) && old.it_interval.tv_sec == 2 && old.it_interval.tv_usec == 500000);
    it = (struct itimerval) {};
    CHECK(setitimer(ITIMER_REAL, &it, &old) == 0 && old.it_value.tv_sec >= 9 && getitimer(ITIMER_REAL, &old) == 0 && old.it_value.tv_sec == 0 && old.it_value.tv_usec == 0);
    setitimer(ITIMER_REAL, &saved, NULL);
    ERR(getitimer(7, &old), EINVAL);
}

static void test_process_vm(void) {
    static char data[10000];
    strcpy(data + 5000, "parent");
    pid_t pid = fork();
    if (pid == 0) { strcpy(data + 5000, "child!"); raise(SIGSTOP); _exit(strcmp(data + 6000, "written") == 0 ? 3 : 4); }
    int s;
    waitpid(pid, &s, WUNTRACED);
    char a[4], b[10000];
    struct iovec local[2] = {{a, 3}, {b, 4}}, remote = {data + 5000, 7};
    CHECK(process_vm_readv(pid, local, 2, &remote, 1, 0) == 7 && memcmp(a, "chi", 3) == 0 && strcmp(b, "ld!") == 0);
    local[0] = (struct iovec) {b, 10000}; remote = (struct iovec) {data, 10000};
    CHECK(process_vm_readv(pid, local, 1, &remote, 1, 0) == 10000 && strcmp(b + 5000, "child!") == 0);
    local[0] = (struct iovec) {"written", 8}; remote = (struct iovec) {data + 6000, 8};
    CHECK(process_vm_writev(pid, local, 1, &remote, 1, 0) == 8);
    remote.iov_base = (void *) 16;
    ERR(process_vm_readv(pid, local, 1, &remote, 1, 0), EFAULT);
    ERR(process_vm_readv(999999, local, 1, &remote, 1, 0), ESRCH);
    kill(pid, SIGCONT);
    CHECK(child_status(pid) == 3 && strcmp(data + 5000, "parent") == 0);
}

static int unshared(void *arg) { return 0; }

static void test_rest(void) {
    int fd = open("/tmp/misc-sync", O_CREAT|O_RDWR|O_TRUNC, 0600), p[2];
    CHECK(pipe(p) == 0 && write(fd, "data", 4) == 4);
    sync();
    CHECK(syncfs(fd) == 0 && sync_file_range(fd, 0, 4, SYNC_FILE_RANGE_WRITE) == 0 && readahead(fd, 0, 4) == 0);
    ERR(sync_file_range(p[0], 0, 1, 2), ESPIPE);
    ERR(syncfs(1000), EBADF);
    struct stat st;
    CHECK(truncate("/tmp/misc-sync", 100) == 0 && fstat(fd, &st) == 0 && st.st_size == 100);
    ERR(truncate("/tmp/misc-missing", 0), ENOENT);
    unlink("/tmp/misc-sync"); close(fd);
    struct iovec iov[2] = {{"ab", 2}, {"cd", 2}};
    char buf[10] = "";
    CHECK(vmsplice(p[1], iov, 2, 0) == 4 && read(p[0], buf, 10) == 4 && strcmp(buf, "abcd") == 0);
    ERR(vmsplice(0 * fd + 1000, iov, 2, 0), EBADF);
    close(p[0]); close(p[1]);
    static char page[8192];
    CHECK(mlock(page, 100) == 0 && munlock(page, 100) == 0 && mlockall(MCL_CURRENT) == 0 && munlockall() == 0 && mlock2(page, 100, 1) == 0);
    struct sched_param sp = {0};
    struct timespec ts;
    CHECK(syscall(SYS_sched_setparam, 0, &sp) == 0 && syscall(SYS_sched_rr_get_interval, 0, &ts) == 0);
    CHECK(setfsuid(0) == (int) geteuid() && setfsgid(0) == (int) getegid());
    struct timex tx = {0};
    CHECK(adjtimex(&tx) == TIME_OK && labs(tx.time.tv_sec - time(NULL)) <= 1);
    tx.modes = ADJ_OFFSET;
    ERR(adjtimex(&tx), EPERM);
    CHECK(unshare(CLONE_FILES|CLONE_FS) == 0);
    ERR(unshare(CLONE_NEWUSER), EPERM);
    ERR(setdomainname("x", 1), EPERM);
    ERR(syscall(SYS_bpf, 0, NULL, 0), EPERM);
    struct { struct file_handle h; char d[128]; } fh = {.h.handle_bytes = 128};
    int mnt;
    ERR(name_to_handle_at(AT_FDCWD, "/", &fh.h, &mnt, 0), EOPNOTSUPP);
}

static void test_sched_priority(void) {
    CHECK(sched_get_priority_min(SCHED_FIFO) == 1 && sched_get_priority_max(SCHED_FIFO) == 99);
    CHECK(sched_get_priority_min(SCHED_RR) == 1 && sched_get_priority_max(SCHED_RR) == 99);
    CHECK(sched_get_priority_min(SCHED_OTHER) == 0 && sched_get_priority_max(SCHED_OTHER) == 0);
    CHECK(sched_get_priority_min(SCHED_BATCH) == 0 && sched_get_priority_max(SCHED_IDLE) == 0);
    ERR(sched_get_priority_min(42), EINVAL);
    ERR(sched_get_priority_max(-1), EINVAL);
}

static void test_splice(void) {
    int p[2], q[2], fd = open("/tmp/misc-splice", O_CREAT|O_RDWR|O_TRUNC, 0600);
    char buf[20] = "";
    CHECK(fd >= 0 && pipe(p) == 0 && pipe(q) == 0);
    // pipe to file, at an offset and at the file position
    loff_t off = 2;
    CHECK(write(p[1], "hello", 5) == 5 && splice(p[0], NULL, fd, &off, 100, 0) == 5 && off == 7);
    CHECK(pread(fd, buf, 20, 0) == 7 && memcmp(buf, "\0\0hello", 7) == 0);
    CHECK(write(p[1], "xy", 2) == 2 && splice(p[0], NULL, fd, NULL, 100, 0) == 2 && lseek(fd, 0, SEEK_CUR) == 2);
    // file to pipe, only as much as asked for
    off = 2;
    memset(buf, 0, sizeof(buf));
    CHECK(splice(fd, &off, p[1], NULL, 3, 0) == 3 && off == 5 && read(p[0], buf, 20) == 3 && strcmp(buf, "hel") == 0);
    // pipe to pipe, without waiting for more than is there
    memset(buf, 0, sizeof(buf));
    CHECK(write(p[1], "abc", 3) == 3 && splice(p[0], NULL, q[1], NULL, 100, 0) == 3 && read(q[0], buf, 20) == 3 && strcmp(buf, "abc") == 0);
    ERR(splice(p[0], NULL, q[1], NULL, 100, SPLICE_F_NONBLOCK), EAGAIN);
    // errors
    ERR(splice(fd, NULL, fd, NULL, 1, 0), EINVAL);
    off = 0;
    ERR(splice(p[0], &off, fd, NULL, 1, 0), ESPIPE);
    ERR(splice(1000, NULL, p[1], NULL, 1, 0), EBADF);
    ERR(splice(p[1], NULL, fd, NULL, 1, 0), EBADF);
    CHECK(splice(p[0], NULL, fd, NULL, 0, 0) == 0);
    // end of file
    close(p[1]);
    CHECK(splice(p[0], NULL, fd, NULL, 10, 0) == 0);
    close(p[0]); close(q[0]); close(q[1]); close(fd);
    unlink("/tmp/misc-splice");
}

static void test_kcmp(void) {
    pid_t me = getpid();
    int fd = open("/tmp/misc-kcmp", O_CREAT|O_RDWR|O_TRUNC, 0600), fd2 = dup(fd), other = open("/tmp/misc-kcmp", O_RDONLY);
    CHECK(syscall(SYS_kcmp, me, me, 1, 0, 0) == 0);
    CHECK(syscall(SYS_kcmp, me, me, 0, fd, fd2) == 0);
    long r = syscall(SYS_kcmp, me, me, 0, fd, other);
    CHECK(r == 1 || r == 2);
    CHECK(syscall(SYS_kcmp, me, me, 0, other, fd) == 3 - r);
    ERR(syscall(SYS_kcmp, me, me, 0, fd, 1000), EBADF);
    ERR(syscall(SYS_kcmp, me, me, 99, 0, 0), EINVAL);
    ERR(syscall(SYS_kcmp, me, 999999, 1, 0, 0), ESRCH);
    int p[2];
    CHECK(pipe(p) == 0);
    pid_t child = fork();
    if (child == 0) {
        char c;
        read(p[0], &c, 1);
        _exit(0);
    }
    r = syscall(SYS_kcmp, me, child, 1, 0, 0);
    CHECK(r == 1 || r == 2);
    CHECK(syscall(SYS_kcmp, me, child, 0, fd, fd) == 0);
    r = syscall(SYS_kcmp, me, child, 2, 0, 0);
    CHECK(r == 1 || r == 2);
    write(p[1], "x", 1);
    waitpid(child, NULL, 0);
    int ep = epoll_create1(0);
    struct epoll_event ev = {.events = EPOLLIN};
    CHECK(epoll_ctl(ep, EPOLL_CTL_ADD, p[0], &ev) == 0);
    struct { uint32_t efd, tfd, toff; } slot = {ep, p[0], 0};
    CHECK(syscall(SYS_kcmp, me, me, 7, p[0], &slot) == 0);
    r = syscall(SYS_kcmp, me, me, 7, fd, &slot);
    CHECK(r == 1 || r == 2);
    slot.toff = 1;
    ERR(syscall(SYS_kcmp, me, me, 7, p[0], &slot), ENOENT);
    slot.efd = fd; slot.toff = 0;
    ERR(syscall(SYS_kcmp, me, me, 7, p[0], &slot), EINVAL);
    close(ep); close(p[0]); close(p[1]); close(fd); close(fd2); close(other);
    unlink("/tmp/misc-kcmp");
}

static void test_process_madvise(void) {
    int pidfd = syscall(434, getpid(), 0);
    char *m = mmap(NULL, 8192, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    CHECK(pidfd >= 0 && m != MAP_FAILED);
    struct iovec iov[2] = {{m, 4096}, {m + 4096, 4096}};
    CHECK(syscall(440, pidfd, iov, 2, 20, 0) == 8192);
    CHECK(syscall(440, pidfd, iov, 1, 21, 0) == 4096);
    ERR(syscall(440, pidfd, iov, 2, 4, 0), EINVAL);
    ERR(syscall(440, pidfd, iov, 2, 20, 1), EINVAL);
    ERR(syscall(440, 1000, iov, 2, 20, 0), EBADF);
    struct iovec odd = {m + 1, 100};
    ERR(syscall(440, pidfd, &odd, 1, 20, 0), EINVAL);
    munmap(m, 8192);
    ERR(syscall(440, pidfd, iov, 2, 20, 0), ENOMEM);
    close(pidfd);
}

static void test_remap_file_pages(void) {
    int fd = open("/tmp/misc-remap", O_CREAT|O_RDWR|O_TRUNC, 0600);
    CHECK(fd >= 0 && pwrite(fd, "A", 1, 0) == 1 && pwrite(fd, "B", 1, 4096) == 1 && pwrite(fd, "C", 1, 8192) == 1 && ftruncate(fd, 12288) == 0);
    char *m = mmap(NULL, 12288, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0);
    CHECK(m != MAP_FAILED && m[0] == 'A' && m[4096] == 'B' && m[8192] == 'C');
    CHECK(remap_file_pages(m, 4096, 0, 2, 0) == 0 && m[0] == 'C' && m[4096] == 'B' && m[8192] == 'C');
    char c = 0;
    m[0] = 'X';
    CHECK(msync(m, 12288, MS_SYNC) == 0 && pread(fd, &c, 1, 8192) == 1 && c == 'X' && m[8192] == 'X');
    CHECK(remap_file_pages(m + 4096, 8192, 0, 0, 0) == 0 && m[4096] == 'A' && m[8192] == 'B');
    ERR(remap_file_pages(m, 4096, PROT_READ, 1, 0), EINVAL);
    ERR(remap_file_pages(m, 4096, 0, 1, 1), EINVAL);
    munmap(m, 12288);
    char *priv = mmap(NULL, 4096, PROT_READ, MAP_PRIVATE, fd, 0);
    ERR(remap_file_pages(priv, 4096, 0, 1, 0), EINVAL);
    munmap(priv, 4096);
    char *anon = mmap(NULL, 4096, PROT_READ, MAP_SHARED|MAP_ANONYMOUS, -1, 0);
    ERR(remap_file_pages(anon, 4096, 0, 1, 0), EINVAL);
    munmap(anon, 4096);
    close(fd);
    unlink("/tmp/misc-remap");
}

static int file_is(const char *path, const char *want) {
    char buf[100] = "";
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return 0;
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    return n == (ssize_t) strlen(want) && strcmp(buf, want) == 0;
}

static void test_bind_mount(void) {
    mkdir("/tmp/bind-src", 0755);
    mkdir("/tmp/bind-src/sub", 0755);
    mkdir("/tmp/bind-dst", 0755);
    mkdir("/tmp/bind-dst2", 0755);
    int fd = open("/tmp/bind-src/sub/f", O_CREAT|O_WRONLY|O_TRUNC, 0644);
    CHECK(fd >= 0 && write(fd, "hello", 5) == 5);
    close(fd);
    CHECK(mount("/tmp/bind-src", "/tmp/bind-dst", NULL, MS_BIND, NULL) == 0);
    CHECK(file_is("/tmp/bind-dst/sub/f", "hello"));
    // changes show up in both places
    fd = open("/tmp/bind-dst/new", O_CREAT|O_WRONLY|O_TRUNC, 0644);
    CHECK(fd >= 0 && write(fd, "new", 3) == 3);
    close(fd);
    CHECK(file_is("/tmp/bind-src/new", "new"));
    CHECK(rename("/tmp/bind-dst/new", "/tmp/bind-dst/sub/moved") == 0 && file_is("/tmp/bind-src/sub/moved", "new"));
    CHECK(unlink("/tmp/bind-dst/sub/moved") == 0 && access("/tmp/bind-src/sub/moved", F_OK) != 0);
    // paths are shown where they were opened
    char cwd[256], link[256];
    CHECK(chdir("/tmp/bind-dst/sub") == 0 && getcwd(cwd, sizeof(cwd)) && strcmp(cwd, "/tmp/bind-dst/sub") == 0);
    CHECK(file_is("f", "hello") && file_is("../sub/f", "hello"));
    ERR(umount("/tmp/bind-dst"), EBUSY);
    CHECK(chdir("/") == 0);
    fd = open("/tmp/bind-dst/sub/f", O_RDONLY);
    char proc_path[64];
    sprintf(proc_path, "/proc/self/fd/%d", fd);
    ssize_t n = readlink(proc_path, link, sizeof(link) - 1);
    CHECK(n > 0 && (link[n] = '\0', strcmp(link, "/tmp/bind-dst/sub/f") == 0));
    close(fd);
    // the same file in both places
    struct stat a, b;
    CHECK(stat("/tmp/bind-src/sub/f", &a) == 0 && stat("/tmp/bind-dst/sub/f", &b) == 0 && a.st_ino == b.st_ino);
    // a bind mount of a bind mount, and of a file
    CHECK(mount("/tmp/bind-dst/sub", "/tmp/bind-dst2", NULL, MS_BIND, NULL) == 0 && file_is("/tmp/bind-dst2/f", "hello"));
    ERR(umount("/tmp/bind-src"), EINVAL);
    CHECK(umount("/tmp/bind-dst2") == 0);
    fd = open("/tmp/bind-file", O_CREAT|O_WRONLY|O_TRUNC, 0644);
    close(fd);
    CHECK(mount("/tmp/bind-src/sub/f", "/tmp/bind-file", NULL, MS_BIND, NULL) == 0 && file_is("/tmp/bind-file", "hello"));
    CHECK(umount("/tmp/bind-file") == 0 && file_is("/tmp/bind-file", ""));
    ERR(mount("/tmp/bind-src", "/tmp/bind-file", NULL, MS_BIND, NULL), ENOTDIR);
    ERR(mount("/tmp/bind-missing", "/tmp/bind-dst2", NULL, MS_BIND, NULL), ENOENT);
    // remount changes the flags
    CHECK(mount(NULL, "/tmp/bind-dst", NULL, MS_REMOUNT|MS_BIND|MS_RDONLY, NULL) == 0);
    ERR(mount(NULL, "/tmp/bind-dst/sub", NULL, MS_REMOUNT, NULL), EINVAL);
    CHECK(umount("/tmp/bind-dst") == 0 && access("/tmp/bind-dst/sub", F_OK) != 0);
    unlink("/tmp/bind-src/sub/f");
    unlink("/tmp/bind-file");
    rmdir("/tmp/bind-src/sub");
    rmdir("/tmp/bind-src");
    rmdir("/tmp/bind-dst");
    rmdir("/tmp/bind-dst2");
}

static void test_tmpfs(void) {
    mkdir("/tmp/tmpfs-test", 0755);
    CHECK(mount("none", "/tmp/tmpfs-test", "tmpfs", 0, "mode=750,uid=12,gid=34") == 0);
    struct stat st;
    CHECK(stat("/tmp/tmpfs-test", &st) == 0 && (st.st_mode & 07777) == 0750 && st.st_uid == 12 && st.st_gid == 34);
    struct statfs sf;
    CHECK(statfs("/tmp/tmpfs-test", &sf) == 0 && sf.f_type == 0x01021994);
    int fd = open("/tmp/tmpfs-test/f", O_CREAT|O_WRONLY|O_TRUNC, 0600);
    CHECK(fd >= 0 && write(fd, "data", 4) == 4);
    ERR(umount("/tmp/tmpfs-test"), EBUSY);
    close(fd);
    CHECK(file_is("/tmp/tmpfs-test/f", "data"));
    CHECK(chown("/tmp/tmpfs-test/f", 5, 6) == 0 && stat("/tmp/tmpfs-test/f", &st) == 0 && st.st_uid == 5 && st.st_gid == 6);
    struct timespec times[2] = {{1000, 0}, {2000, 0}};
    CHECK(utimensat(AT_FDCWD, "/tmp/tmpfs-test/f", times, 0) == 0 && stat("/tmp/tmpfs-test/f", &st) == 0 && st.st_mtime == 2000);
    CHECK(mkdir("/tmp/tmpfs-test/d", 0700) == 0 && rename("/tmp/tmpfs-test/f", "/tmp/tmpfs-test/d/g") == 0);
    CHECK(link("/tmp/tmpfs-test/d/g", "/tmp/tmpfs-test/h") == 0 && stat("/tmp/tmpfs-test/h", &st) == 0 && st.st_nlink == 2);
    CHECK(symlink("d/g", "/tmp/tmpfs-test/l") == 0 && file_is("/tmp/tmpfs-test/l", "data"));
    CHECK(mknod("/tmp/tmpfs-test/null", S_IFCHR | 0666, makedev(1, 3)) == 0 && stat("/tmp/tmpfs-test/null", &st) == 0 && S_ISCHR(st.st_mode));
    CHECK(unlink("/tmp/tmpfs-test/h") == 0 && unlink("/tmp/tmpfs-test/l") == 0 && unlink("/tmp/tmpfs-test/d/g") == 0 && rmdir("/tmp/tmpfs-test/d") == 0);
    char cwd[256];
    CHECK(chdir("/tmp/tmpfs-test") == 0 && getcwd(cwd, sizeof(cwd)) && strcmp(cwd, "/tmp/tmpfs-test") == 0 && chdir("/") == 0);
    CHECK(umount("/tmp/tmpfs-test") == 0 && access("/tmp/tmpfs-test/null", F_OK) != 0);
    // empty again after mounting it again
    CHECK(mount("none", "/tmp/tmpfs-test", "tmpfs", 0, NULL) == 0 && access("/tmp/tmpfs-test/null", F_OK) != 0);
    CHECK(stat("/tmp/tmpfs-test", &st) == 0 && (st.st_mode & 07777) == 01777);
    CHECK(umount("/tmp/tmpfs-test") == 0);
    ERR(mount("none", "/tmp/tmpfs-test", "tmpfs", 0, "mode=9"), EINVAL);
    rmdir("/tmp/tmpfs-test");
}

static void test_readonly_mount(void) {
    const char *d = "/tmp/ro-test";
    mkdir(d, 0755);
    mkdir("/tmp/ro-bind", 0755);
    CHECK(mount("none", d, "tmpfs", 0, NULL) == 0);
    int fd = open("/tmp/ro-test/f", O_CREAT|O_WRONLY, 0644);
    CHECK(fd >= 0 && write(fd, "data", 4) == 4 && close(fd) == 0);
    CHECK(mkfifo("/tmp/ro-test/p", 0666) == 0 && mkdir("/tmp/ro-test/d", 0755) == 0);
    CHECK(mount(NULL, d, NULL, MS_REMOUNT | MS_RDONLY, NULL) == 0);
    struct statfs sf;
    CHECK(statfs(d, &sf) == 0 && (sf.f_flags & ST_RDONLY));
    ERR(open("/tmp/ro-test/f", O_WRONLY), EROFS);
    ERR(open("/tmp/ro-test/f", O_RDONLY | O_TRUNC), EROFS);
    ERR(open("/tmp/ro-test/new", O_CREAT | O_WRONLY, 0644), EROFS);
    ERR(open("/tmp/ro-test/f", O_CREAT | O_EXCL | O_RDONLY, 0644), EEXIST);
    fd = open("/tmp/ro-test/f", O_CREAT | O_RDONLY, 0644);
    CHECK(fd >= 0);
    ERR(fchmod(fd, 0600), EROFS);
    ERR(fsetxattr(fd, "user.x", "1", 1, 0), EROFS);
    close(fd);
    CHECK(file_is("/tmp/ro-test/f", "data"));
    ERR(unlink("/tmp/ro-test/f"), EROFS);
    ERR(rmdir("/tmp/ro-test/d"), EROFS);
    ERR(mkdir("/tmp/ro-test/e", 0755), EROFS);
    ERR(rename("/tmp/ro-test/f", "/tmp/ro-test/g"), EROFS);
    ERR(link("/tmp/ro-test/f", "/tmp/ro-test/g"), EROFS);
    ERR(symlink("f", "/tmp/ro-test/s"), EROFS);
    ERR(mknod("/tmp/ro-test/n", S_IFIFO | 0666, 0), EROFS);
    ERR(chmod("/tmp/ro-test/f", 0600), EROFS);
    ERR(chown("/tmp/ro-test/f", 1, 1), EROFS);
    ERR(truncate("/tmp/ro-test/f", 0), EROFS);
    ERR(utimensat(AT_FDCWD, "/tmp/ro-test/f", NULL, 0), EROFS);
    ERR(setxattr("/tmp/ro-test/f", "user.x", "1", 1, 0), EROFS);
    // A pipe can still be written to
    fd = open("/tmp/ro-test/p", O_RDWR);
    CHECK(fd >= 0 && write(fd, "x", 1) == 1);
    close(fd);
    // Writable again
    CHECK(mount(NULL, d, NULL, MS_REMOUNT, NULL) == 0 && unlink("/tmp/ro-test/f") == 0);
    CHECK(statfs(d, &sf) == 0 && !(sf.f_flags & ST_RDONLY));

    // A read-only bind mount of a writable folder
    fd = open("/tmp/ro-test/f", O_CREAT|O_WRONLY, 0644);
    CHECK(fd >= 0 && write(fd, "data", 4) == 4 && close(fd) == 0);
    CHECK(mount(d, "/tmp/ro-bind", NULL, MS_BIND, NULL) == 0);
    CHECK(mount(NULL, "/tmp/ro-bind", NULL, MS_REMOUNT | MS_BIND | MS_RDONLY, NULL) == 0);
    ERR(open("/tmp/ro-bind/f", O_WRONLY), EROFS);
    ERR(unlink("/tmp/ro-bind/f"), EROFS);
    CHECK(file_is("/tmp/ro-bind/f", "data"));
    // The folder it shows can still be written to
    fd = open("/tmp/ro-test/f", O_WRONLY | O_APPEND);
    CHECK(fd >= 0 && close(fd) == 0);
    CHECK(umount("/tmp/ro-bind") == 0 && umount(d) == 0);
    // Mounted read-only from the start
    CHECK(mount("none", d, "tmpfs", MS_RDONLY, NULL) == 0);
    ERR(mkdir("/tmp/ro-test/e", 0755), EROFS);
    CHECK(umount(d) == 0);
    rmdir(d);
    rmdir("/tmp/ro-bind");
}

// What strace and debuggers use: stops at system calls, events, registers
#ifndef PTRACE_GET_SYSCALL_INFO
#define PTRACE_GET_SYSCALL_INFO 0x420e
#endif
struct psi { uint8_t op, pad[3]; uint32_t arch; uint64_t ip, sp; union { struct { uint64_t nr, args[6]; } entry; struct { int64_t rval; uint8_t is_error; } exit; }; };
struct pt_regs64 { uint64_t regs[31], sp, pc, pstate; };
static volatile long ptrace_word = 0x1122334455667788;

static void test_ptrace(void) {
    ERR(ptrace(PTRACE_SEIZE, getpid(), 0, 0), EIO);
    ERR(ptrace(PTRACE_CONT, 999999, 0, 0), ESRCH);
    pid_t pid = fork();
    if (pid == 0) {
        ptrace(PTRACE_TRACEME, 0, 0, 0);
        raise(SIGSTOP);
        syscall(SYS_chdir, "");
        long r = syscall(SYS_getppid);
        // The tracer skips this one and makes it return 77
        _exit(r == 77 && ptrace_word == 42 ? 5 : 6);
    }
    int st;
    CHECK(waitpid(pid, &st, 0) == pid && WIFSTOPPED(st) && WSTOPSIG(st) == SIGSTOP);
    ERR(ptrace(PTRACE_SETOPTIONS, pid, 0, 0x80), EINVAL); // PTRACE_O_TRACESECCOMP
    CHECK(ptrace(PTRACE_SETOPTIONS, pid, 0, PTRACE_O_TRACESYSGOOD | PTRACE_O_TRACEEXIT) == 0);
    struct psi info;
    CHECK(ptrace(PTRACE_GET_SYSCALL_INFO, pid, sizeof(info), &info) == 24 && info.op == 0 && info.arch == 0xc00000b7 && info.ip && info.sp);
    siginfo_t si;
    CHECK(ptrace(PTRACE_GETSIGINFO, pid, 0, &si) == 0 && si.si_signo == SIGSTOP);
    errno = 0;
    CHECK(ptrace(PTRACE_PEEKDATA, pid, &ptrace_word, 0) == 0x1122334455667788 && errno == 0);
    CHECK(ptrace(PTRACE_POKEDATA, pid, &ptrace_word, 42) == 0);
    ERR(ptrace(PTRACE_PEEKUSER, pid, 0, 0), EIO);

    // chdir("") fails with ENOENT, seen at the entry and exit stops
    int chdir_ok = 0, getppid_ok = 0, exit_ok = 0;
    for (int i = 0; i < 10; i++) {
        if (ptrace(PTRACE_SYSCALL, pid, 0, 0) != 0) break;
        if (waitpid(pid, &st, 0) != pid || !WIFSTOPPED(st)) break;
        if (st >> 8 == (SIGTRAP | PTRACE_EVENT_EXIT << 8)) {
            unsigned long msg = 0;
            exit_ok = ptrace(PTRACE_GETEVENTMSG, pid, 0, &msg) == 0 && msg == 5 << 8;
            break;
        }
        if (WSTOPSIG(st) != (SIGTRAP | 0x80)) continue;
        int n = ptrace(PTRACE_GET_SYSCALL_INFO, pid, sizeof(info), &info);
        if (info.op == 1 && info.entry.nr == SYS_chdir && n == 80) {
            CHECK(ptrace(PTRACE_SYSCALL, pid, 0, 0) == 0 && waitpid(pid, &st, 0) == pid && WSTOPSIG(st) == (SIGTRAP | 0x80));
            n = ptrace(PTRACE_GET_SYSCALL_INFO, pid, sizeof(info), &info);
            chdir_ok = n == 33 && info.op == 2 && info.exit.is_error && info.exit.rval == -ENOENT;
        } else if (info.op == 1 && info.entry.nr == SYS_getppid) {
            struct pt_regs64 regs;
            struct iovec iov = {&regs, sizeof(regs)};
            CHECK(ptrace(PTRACE_GETREGSET, pid, 1, &iov) == 0 && iov.iov_len == sizeof(regs) && regs.regs[8] == SYS_getppid && regs.pc == info.ip);
            int nr = -1;
            struct iovec niov = {&nr, sizeof(nr)};
            CHECK(ptrace(PTRACE_SETREGSET, pid, 0x404, &niov) == 0); // NT_ARM_SYSTEM_CALL: skip it
            regs.regs[0] = 77;
            CHECK(ptrace(PTRACE_SETREGSET, pid, 1, &iov) == 0);
            CHECK(ptrace(PTRACE_SYSCALL, pid, 0, 0) == 0 && waitpid(pid, &st, 0) == pid);
            n = ptrace(PTRACE_GET_SYSCALL_INFO, pid, sizeof(info), &info);
            getppid_ok = info.op == 2 && info.exit.rval == 77;
        }
    }
    CHECK(chdir_ok);
    CHECK(getppid_ok);
    CHECK(exit_ok);
    CHECK(ptrace(PTRACE_CONT, pid, 0, 0) == 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 5);

    // Following a forked child, then detaching
    pid = fork();
    if (pid == 0) {
        ptrace(PTRACE_TRACEME, 0, 0, 0);
        raise(SIGSTOP);
        pid_t c = fork();
        if (c == 0) _exit(3);
        _exit(child_status(c) == 3 ? 4 : 1);
    }
    CHECK(waitpid(pid, &st, 0) == pid && WSTOPSIG(st) == SIGSTOP);
    CHECK(ptrace(PTRACE_SETOPTIONS, pid, 0, PTRACE_O_TRACEFORK) == 0);
    CHECK(ptrace(PTRACE_CONT, pid, 0, 0) == 0 && waitpid(pid, &st, 0) == pid && st >> 8 == (SIGTRAP | PTRACE_EVENT_FORK << 8));
    unsigned long grandchild = 0;
    CHECK(ptrace(PTRACE_GETEVENTMSG, pid, 0, &grandchild) == 0 && grandchild > 0);
    CHECK(waitpid(grandchild, &st, __WALL) == (pid_t) grandchild && WIFSTOPPED(st) && WSTOPSIG(st) == SIGSTOP);
    CHECK(ptrace(PTRACE_CONT, grandchild, 0, 0) == 0);
    CHECK(waitpid(grandchild, &st, __WALL) == (pid_t) grandchild && WIFEXITED(st) && WEXITSTATUS(st) == 3);
    CHECK(ptrace(PTRACE_DETACH, pid, 0, 0) == 0);
    CHECK(child_status(pid) == 4);

    // Attaching to a running process
    pid = fork();
    if (pid == 0) { for (int i = 0; i < 300; i++) usleep(10000); _exit(7); }
    CHECK(ptrace(PTRACE_ATTACH, pid, 0, 0) == 0);
    ERR(ptrace(PTRACE_ATTACH, pid, 0, 0), EPERM);
    CHECK(waitpid(pid, &st, 0) == pid && WIFSTOPPED(st) && WSTOPSIG(st) == SIGSTOP);
    CHECK(ptrace(PTRACE_KILL, pid, 0, 0) == 0);
    CHECK(child_status(pid) == -SIGKILL);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    alarm(60);
    test_xattr();
    test_mq();
    test_signals();
    test_process_vm();
    test_rest();
    test_sched_priority();
    test_splice();
    test_kcmp();
    test_process_madvise();
    test_remap_file_pages();
    test_bind_mount();
    test_tmpfs();
    test_readonly_mount();
    test_ptrace();
    printf("%d of %d failed\n", failures, tests);
    return failures != 0;
}
