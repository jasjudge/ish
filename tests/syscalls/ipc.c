// Tests for System V IPC and shared futexes. Compile and run this inside Shellix:
// gcc -o ipc ipc.c -lpthread && ./ipc
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/futex.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/mman.h>
#include <sys/msg.h>
#include <sys/sem.h>
#include <sys/shm.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int tests, failures;
#define CHECK(x) do { tests++; if (!(x)) { failures++; printf("FAILED line %d: %s (errno %d %s)\n", __LINE__, #x, errno, strerror(errno)); } } while (0)
#define ERR(x, e) do { errno = 0; long r_ = (long) (x); tests++; if (r_ != -1 || errno != (e)) { failures++; printf("FAILED line %d: %s = %ld, errno %d %s, expected %s\n", __LINE__, #x, r_, errno, strerror(errno), #e); } } while (0)
static long ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000 + t.tv_nsec / 1000000; }
static int child_status(pid_t pid) { int s; waitpid(pid, &s, 0); return WIFEXITED(s) ? WEXITSTATUS(s) : -1; }

static void test_shm(void) {
    key_t key = 0x51000000 | getpid();
    ERR(shmget(key, 100, 0), ENOENT);
    int id = shmget(key, 100000, IPC_CREAT|IPC_EXCL|0600);
    CHECK(id >= 0);
    ERR(shmget(key, 100000, IPC_CREAT|IPC_EXCL|0600), EEXIST);
    CHECK(shmget(key, 100, 0) == id);
    ERR(shmget(key, 200000, 0), EINVAL);
    ERR(shmget(IPC_PRIVATE, 0, 0600), EINVAL);
    struct shmid_ds ds;
    CHECK(shmctl(id, IPC_STAT, &ds) == 0);
    CHECK(ds.shm_segsz == 100000 && ds.shm_nattch == 0 && ds.shm_cpid == getpid() && (ds.shm_perm.mode & 0777) == 0600 && ds.shm_perm.__key == key);
    char *a = shmat(id, NULL, 0);
    CHECK(a != (void *) -1 && a[0] == 0 && a[99999] == 0);
    char *b = shmat(id, NULL, 0);
    CHECK(b != (void *) -1 && b != a);
    strcpy(a + 50000, "hello");
    CHECK(strcmp(b + 50000, "hello") == 0);
    CHECK(shmctl(id, IPC_STAT, &ds) == 0 && ds.shm_nattch == 2 && ds.shm_lpid == getpid());
    const char *r = shmat(id, NULL, SHM_RDONLY);
    CHECK(strcmp(r + 50000, "hello") == 0);
    // at a specific address
    char *hole = mmap(NULL, 200000, PROT_NONE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    ERR(shmat(id, hole, 0), EINVAL);
    ERR(shmat(id, hole + 1, 0), EINVAL);
    CHECK(shmat(id, hole, SHM_REMAP) == hole && strcmp(hole + 50000, "hello") == 0);
    CHECK(shmdt(hole) == 0);
    ERR(shmdt(hole), EINVAL);
    // an unrelated program, not through fork
    pid_t pid = fork();
    if (pid == 0) {
        char arg[20];
        sprintf(arg, "%d", id);
        execl("/proc/self/exe", "ipc", "attach", arg, NULL);
        _exit(99);
    }
    CHECK(child_status(pid) == 0);
    CHECK(strcmp(a + 60000, "from exec") == 0);
    CHECK(shmdt(a) == 0 && shmdt(b) == 0 && shmdt(r) == 0);
    ERR(shmdt(a), EINVAL);
    CHECK(shmctl(id, IPC_STAT, &ds) == 0 && ds.shm_nattch == 0);
    ds.shm_perm.mode = 0640;
    CHECK(shmctl(id, IPC_SET, &ds) == 0 && shmctl(id, IPC_STAT, &ds) == 0 && (ds.shm_perm.mode & 0777) == 0640);
    // it stays until it's detached
    a = shmat(id, NULL, 0);
    CHECK(strcmp(a + 60000, "from exec") == 0);
    CHECK(shmctl(id, IPC_RMID, NULL) == 0);
    ERR(shmget(key, 0, 0), ENOENT);
    CHECK(strcmp(a + 60000, "from exec") == 0);
    CHECK(shmctl(id, IPC_STAT, &ds) == 0 && ds.shm_nattch == 1 && ds.shm_perm.mode & SHM_DEST);
    CHECK(shmdt(a) == 0);
    ERR(shmctl(id, IPC_STAT, &ds), EINVAL);
    ERR(shmat(id, NULL, 0), EINVAL);
    // exiting detaches
    id = shmget(IPC_PRIVATE, 5000, IPC_CREAT|0600);
    pid = fork();
    if (pid == 0) { shmat(id, NULL, 0); _exit(0); }
    child_status(pid);
    CHECK(shmctl(id, IPC_STAT, &ds) == 0 && ds.shm_nattch == 0);
    CHECK(shmctl(id, IPC_RMID, NULL) == 0);
    ERR(shmctl(id, IPC_STAT, &ds), EINVAL);
}

union semun { int val; struct semid_ds *buf; unsigned short *array; };
static int op1(int id, int num, int op, int flags) { struct sembuf b = {num, op, flags}; return semop(id, &b, 1); }

static void test_sem(void) {
    key_t key = 0x52000000 | getpid();
    int id = semget(key, 3, IPC_CREAT|IPC_EXCL|0600);
    CHECK(id >= 0 && semget(key, 0, 0) == id);
    ERR(semget(key, 4, 0), EINVAL);
    ERR(semget(IPC_PRIVATE, 0, 0600), EINVAL);
    unsigned short values[3] = {1, 2, 3}, got[3];
    CHECK(semctl(id, 0, SETALL, (union semun) {.array = values}) == 0);
    CHECK(semctl(id, 0, GETALL, (union semun) {.array = got}) == 0 && memcmp(values, got, sizeof(got)) == 0);
    CHECK(semctl(id, 1, SETVAL, (union semun) {.val = 7}) == 0 && semctl(id, 1, GETVAL) == 7);
    ERR(semctl(id, 1, SETVAL, (union semun) {.val = 40000}), ERANGE);
    ERR(semctl(id, 3, GETVAL), EINVAL);
    CHECK(op1(id, 0, -1, 0) == 0 && semctl(id, 0, GETVAL) == 0 && semctl(id, 0, GETPID) == getpid());
    ERR(op1(id, 0, -1, IPC_NOWAIT), EAGAIN);
    ERR(op1(id, 1, 0, IPC_NOWAIT), EAGAIN);
    ERR(op1(id, 3, 1, 0), EFBIG);
    // all or nothing
    struct sembuf both[2] = {{1, -7, 0}, {0, -1, IPC_NOWAIT}};
    ERR(semop(id, both, 2), EAGAIN);
    CHECK(semctl(id, 1, GETVAL) == 7);
    struct timespec ts = {0, 50000000};
    struct sembuf wait = {0, -1, 0};
    long start = ms();
    ERR(semtimedop(id, &wait, 1, &ts), EAGAIN);
    CHECK(ms() - start >= 45 && ms() - start < 1000);
    // between processes
    pid_t pid = fork();
    if (pid == 0) { _exit(op1(id, 0, -1, 0) == 0 ? 3 : 4); }
    usleep(100000);
    CHECK(semctl(id, 0, GETNCNT) == 1);
    CHECK(op1(id, 0, 1, 0) == 0 && child_status(pid) == 3);
    pid = fork();
    if (pid == 0) { _exit(op1(id, 1, 0, 0) == 0 ? 3 : 4); }
    usleep(100000);
    CHECK(semctl(id, 1, GETZCNT) == 1);
    CHECK(op1(id, 1, -7, 0) == 0 && child_status(pid) == 3);
    // undo
    semctl(id, 2, SETVAL, (union semun) {.val = 5});
    pid = fork();
    if (pid == 0) { op1(id, 2, -3, SEM_UNDO); op1(id, 2, -1, SEM_UNDO); _exit(semctl(id, 2, GETVAL)); }
    CHECK(child_status(pid) == 1 && semctl(id, 2, GETVAL) == 5);
    pid = fork();
    if (pid == 0) { op1(id, 2, -5, SEM_UNDO); kill(getpid(), SIGKILL); }
    child_status(pid);
    CHECK(semctl(id, 2, GETVAL) == 5);
    // deleting it wakes up everyone
    pid = fork();
    if (pid == 0) { _exit(op1(id, 0, -1, 0) == -1 && errno == EIDRM ? 3 : 4); }
    usleep(100000);
    struct semid_ds ds;
    CHECK(semctl(id, 0, IPC_STAT, (union semun) {.buf = &ds}) == 0 && ds.sem_nsems == 3 && (ds.sem_perm.mode & 0777) == 0600 && ds.sem_otime > 0);
    CHECK(semctl(id, 0, IPC_RMID) == 0 && child_status(pid) == 3);
    ERR(op1(id, 0, 1, 0), EINVAL);

    // many processes taking turns
    id = semget(IPC_PRIVATE, 1, 0600);
    semctl(id, 0, SETVAL, (union semun) {.val = 1});
    int *counter = mmap(NULL, 4096, PROT_READ|PROT_WRITE, MAP_SHARED|MAP_ANONYMOUS, -1, 0);
    for (int i = 0; i < 8; i++)
        if (fork() == 0) {
            for (int j = 0; j < 500; j++) { op1(id, 0, -1, SEM_UNDO); int v = *(volatile int *) counter; if (j % 50 == 0) sched_yield(); *counter = v + 1; op1(id, 0, 1, SEM_UNDO); }
            _exit(0);
        }
    for (int i = 0; i < 8; i++) wait4(-1, NULL, 0, NULL);
    CHECK(*counter == 4000 && semctl(id, 0, GETVAL) == 1);
    semctl(id, 0, IPC_RMID);
}

static void test_msg(void) {
    struct { long type; char text[100]; } m;
    int id = msgget(IPC_PRIVATE, 0600);
    CHECK(id >= 0);
    for (int i = 1; i <= 4; i++) { m.type = i % 3 + 1; sprintf(m.text, "message %d", i); CHECK(msgsnd(id, &m, strlen(m.text) + 1, 0) == 0); } // types 2 3 1 2
    struct msqid_ds ds;
    CHECK(msgctl(id, IPC_STAT, &ds) == 0 && ds.msg_qnum == 4 && ds.msg_cbytes == 40 && ds.msg_lspid == getpid());
    CHECK(msgrcv(id, &m, 100, 3, 0) == 10 && m.type == 3 && strcmp(m.text, "message 2") == 0);
    CHECK(msgrcv(id, &m, 100, -2, 0) == 10 && m.type == 1 && strcmp(m.text, "message 3") == 0);
    ERR(msgrcv(id, &m, 5, 0, 0), E2BIG);
    CHECK(msgrcv(id, &m, 5, 0, MSG_NOERROR) == 5 && memcmp(m.text, "messa", 5) == 0);
    ERR(msgrcv(id, &m, 100, 9, IPC_NOWAIT), ENOMSG);
    CHECK(msgrcv(id, &m, 100, 9, MSG_EXCEPT|IPC_NOWAIT) == 10 && strcmp(m.text, "message 4") == 0);
    m.type = 0;
    ERR(msgsnd(id, &m, 1, 0), EINVAL);
    pid_t pid = fork();
    if (pid == 0) { ssize_t n = msgrcv(id, &m, 100, 5, 0); _exit(n == 3 && memcmp(m.text, "abc", 3) == 0 ? 3 : 4); }
    usleep(50000);
    m.type = 5; memcpy(m.text, "abc", 3);
    CHECK(msgsnd(id, &m, 3, 0) == 0 && child_status(pid) == 3);
    // full
    m.type = 1;
    int n = 0;
    while (msgsnd(id, &m, 100, IPC_NOWAIT) == 0) n++;
    CHECK(errno == EAGAIN && n == 655);
    pid = fork();
    if (pid == 0) { _exit(msgsnd(id, &m, 100, 0) == 0 ? 3 : 4); }
    usleep(50000);
    CHECK(msgrcv(id, &m, 100, 0, 0) == 100 && child_status(pid) == 3);
    pid = fork();
    if (pid == 0) { _exit(msgrcv(id, &m, 100, 77, 0) == -1 && errno == EIDRM ? 3 : 4); }
    usleep(50000);
    CHECK(msgctl(id, IPC_RMID, NULL) == 0 && child_status(pid) == 3);
}

static void test_shared_futex(void) {
    // the same file, mapped separately
    int fd = shm_open("/ipc-test", O_CREAT|O_RDWR, 0600);
    CHECK(fd >= 0 && ftruncate(fd, 3 * 4096) == 0);
    sem_t *s = mmap(NULL, 3 * 4096, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0);
    s = (void *) s + 4096;
    sem_init(s, 1, 0);
    sem_init(s + 1, 1, 0);
    pid_t pid = fork();
    if (pid == 0) {
        execl("/proc/self/exe", "ipc", "futex", NULL);
        _exit(99);
    }
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 5;
    long start = ms();
    CHECK(sem_timedwait(s, &ts) == 0 && ms() - start < 2000);
    usleep(100000);
    sem_post(s + 1);
    CHECK(child_status(pid) == 0);
    shm_unlink("/ipc-test");
    // two mappings in one process
    void *a = mmap(NULL, 4096, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 4096), *b = mmap(NULL, 4096, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 4096);
    CHECK(a != b);
    sem_init(a, 1, 0);
    pid = fork();
    if (pid == 0) { usleep(100000); sem_post(b); _exit(0); }
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 5;
    start = ms();
    CHECK(sem_timedwait(a, &ts) == 0 && ms() - start < 2000);
    child_status(pid);
    close(fd);
    // a robust mutex in shared memory
    pthread_mutex_t *m = mmap(NULL, 4096, PROT_READ|PROT_WRITE, MAP_SHARED|MAP_ANONYMOUS, -1, 0);
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_setpshared(&attr, PTHREAD_PROCESS_SHARED);
    pthread_mutexattr_setrobust(&attr, PTHREAD_MUTEX_ROBUST);
    pthread_mutex_init(m, &attr);
    pid = fork();
    if (pid == 0) { pthread_mutex_lock(m); usleep(100000); _exit(0); }
    usleep(50000);
    int err = pthread_mutex_lock(m);
    if (err != EOWNERDEAD) { failures++; printf("FAILED robust mutex: %s\n", strerror(err)); }
    tests++;
    child_status(pid);
}

static void test_big_offset(void) {
    int fd = open("/tmp/big-offset", O_CREAT|O_RDWR|O_TRUNC, 0600);
    off_t off = 5ull << 30;
    CHECK(pwrite(fd, "low", 4, off & 0xffffffff) == 4 && pwrite(fd, "high", 5, off) == 5);
    char *p = mmap(NULL, 4096, PROT_READ, MAP_PRIVATE, fd, off);
    CHECK(p != MAP_FAILED && strcmp(p, "high") == 0);
    unlink("/tmp/big-offset");
    close(fd);
}

int main(int argc, char **argv) {
    alarm(60);
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc > 2 && strcmp(argv[1], "attach") == 0) {
        char *p = shmat(atoi(argv[2]), NULL, 0);
        if (p == (void *) -1 || strcmp(p + 50000, "hello") != 0) return 1;
        strcpy(p + 60000, "from exec");
        return 0;
    }
    if (argc > 1 && strcmp(argv[1], "futex") == 0) {
        int fd = shm_open("/ipc-test", O_RDWR, 0);
        sem_t *s = mmap(NULL, 4096, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 4096);
        usleep(100000);
        sem_post(s);
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += 5;
        return sem_timedwait(s + 1, &ts) != 0;
    }
    test_shm();
    test_sem();
    test_msg();
    test_shared_futex();
    test_big_offset();
    printf("%d of %d failed\n", failures, tests);
    return failures != 0;
}
