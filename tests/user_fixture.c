#include "syscall.h"
#include <stdbool.h>
#include <cos/fs.h>
#include <coslib.h>
#include <stdatomic.h>

static volatile uint64_t zero_word;
static volatile uint64_t data_word = 0x8123;
static _Alignas(4096) uint8_t crossing[8192];

static bool registers_preserved(long number, long first, long second, long expected)
{
    register long a0 __asm__("a0") = first;
    register long a1 __asm__("a1") = second;
    register long a2 __asm__("a2") = 12;
    register long a3 __asm__("a3") = 13;
    register long a4 __asm__("a4") = 14;
    register long a5 __asm__("a5") = 15;
    register long a6 __asm__("a6") = 16;
    register long a7 __asm__("a7") = number;
    register long t0 __asm__("t0") = 0x123456789abcdefL;
    register long t6 __asm__("t6") = -31;
    __asm__ volatile ("ecall" : "+r"(a0), "+r"(a1), "+r"(a2), "+r"(a3), "+r"(a4),
                      "+r"(a5), "+r"(a6), "+r"(a7), "+r"(t0), "+r"(t6) :: "memory");
    return a0 == expected && a1 == second && a2 == 12 && a3 == 13 && a4 == 14 && a5 == 15 &&
           a6 == 16 && a7 == number && t0 == 0x123456789abcdefL && t6 == -31;
}

static int normal(void)
{
    long pid = cos_syscall3(COS_SYS_GETPID, 0, 0, 0);
    if (zero_word != 0 || data_word != 0x8123 || pid <= 0 ||
        !registers_preserved(COS_SYS_GETPID, 0, 11, pid) ||
        !registers_preserved(COS_SYS_YIELD, 99, 11, 0) ||
        !registers_preserved((1L << 32) | COS_SYS_GETPID, 99, 11, -COS_ENOSYS)) {
        return 90;
    }
    data_word = 0;
    crossing[4094] = 'O';
    crossing[4095] = 'K';
    crossing[4096] = '!';
    crossing[4097] = '\n';
    if (cos_syscall3(COS_SYS_WRITE, 1, (uintptr_t)&crossing[4094], 4) != 4 ||
        cos_syscall3(COS_SYS_YIELD, 0, 0, 0) != 0 ||
        cos_syscall3(COS_SYS_GETPID, 0, 0, 0) != pid ||
        cos_syscall3(0, 0, 0, 0) != -COS_ENOSYS ||
        cos_syscall3(999, 0, 0, 0) != -COS_ENOSYS ||
        cos_syscall3(-1, 0, 0, 0) != -COS_ENOSYS) {
        return 91;
    }
    return 17;
}

static int bad_pointers(void)
{
    const uintptr_t kernel = 0x80200000;
    return cos_syscall3(COS_SYS_WRITE, 1, 0, 4) == -COS_EFAULT &&
           cos_syscall3(COS_SYS_WRITE, 1, kernel, 4) == -COS_EFAULT &&
           cos_syscall3(COS_SYS_WRITE, 1, 0x0ffffffe, 4) == -COS_EFAULT &&
           cos_syscall3(COS_SYS_WRITE, 1, 0x0fffbff0, 4) == -COS_EFAULT &&
           cos_syscall3(COS_SYS_WRITE, 1, UINTPTR_MAX - 1, 4) == -COS_EFAULT &&
           cos_syscall3(COS_SYS_WRITE, 1, 0, 0) == 0 &&
           cos_syscall3(COS_SYS_WRITE, 9, 0, 0) == -COS_EBADF &&
           cos_syscall3(COS_SYS_WRITE, 1, 0, COS_WRITE_MAX + 1) == -COS_EINVAL &&
           cos_syscall3(COS_SYS_EXIT, 256, 0, 0) == -COS_EINVAL ? 23 : 92;
}

static int filesystem(void)
{
    static const char dir[] = "/vfs-test";
    static const char path[] = "/vfs-test/file";
    static const char data[] = "data";
    char buffer[4];
    struct cos_dirent entry;
    struct cos_pollfd pollfd;
    int32_t ends[2];
    if (cos_syscall3(COS_SYS_OPEN, 0, 0, 0) != -COS_EFAULT ||
        cos_syscall3(COS_SYS_MKDIR, (uintptr_t)dir, 0, 0) != 0) {
        return 97;
    }
    long fd = cos_syscall3(COS_SYS_OPEN, (uintptr_t)path, COS_O_CREAT | COS_O_RDWR, 0);
    if (fd != 3 || cos_syscall3(COS_SYS_WRITE, fd, (uintptr_t)data, 4) != 4 ||
        cos_syscall3(COS_SYS_CLOSE, fd, 0, 0) != 0 ||
        cos_syscall3(COS_SYS_CLOSE, fd, 0, 0) != -COS_EBADF ||
        cos_syscall3(COS_SYS_OPEN, (uintptr_t)path, 0, 0) != fd ||
        cos_syscall3(COS_SYS_READ, fd, (uintptr_t)data, 4) != -COS_EFAULT ||
        cos_syscall3(COS_SYS_READ, fd, (uintptr_t)buffer, 4) != 4 ||
        buffer[0] != 'd' || buffer[3] != 'a' ||
        cos_syscall3(COS_SYS_READ, fd, (uintptr_t)buffer, 4) != 0 ||
        cos_syscall3(COS_SYS_CLOSE, fd, 0, 0) != 0) {
        return 98;
    }
    long directory = cos_syscall3(COS_SYS_OPEN, (uintptr_t)dir, COS_O_DIRECTORY, 0);
    if (directory != 3 || cos_syscall3(COS_SYS_READDIR, directory, 0, 0) != -COS_EFAULT ||
        cos_syscall3(COS_SYS_READDIR, directory, (uintptr_t)&entry, 0) != 1 ||
        entry.type != COS_DT_FILE || entry.name[0] != 'f' || entry.name[4] != 0 ||
        cos_syscall3(COS_SYS_READDIR, directory, (uintptr_t)&entry, 0) != 0 ||
        cos_syscall3(COS_SYS_CLOSE, directory, 0, 0) != 0 ||
        cos_syscall3(COS_SYS_RMDIR, (uintptr_t)dir, 0, 0) != -COS_ENOTEMPTY ||
        cos_syscall3(COS_SYS_UNLINK, (uintptr_t)path, 0, 0) != 0 ||
        cos_syscall3(COS_SYS_RMDIR, (uintptr_t)dir, 0, 0) != 0 ||
        cos_syscall3(COS_SYS_PIPE, 0, 0, 0) != -COS_EFAULT ||
        cos_syscall3(COS_SYS_PIPE, (uintptr_t)ends, 0, 0) != 0 || ends[0] != 3 || ends[1] != 4) {
        return 99;
    }
    pollfd = (struct cos_pollfd){.fd = ends[0], .events = COS_POLLIN};
    if (cos_syscall3(COS_SYS_POLL, 0, 1, 0) != -COS_EFAULT ||
        cos_syscall3(COS_SYS_POLL, (uintptr_t)&pollfd, 1, 1) != 0 || pollfd.revents != 0 ||
        cos_syscall3(COS_SYS_WRITE, ends[1], (uintptr_t)data, 4) != 4 ||
        cos_syscall3(COS_SYS_POLL, (uintptr_t)&pollfd, 1, 0) != 1 || pollfd.revents != COS_POLLIN ||
        cos_syscall3(COS_SYS_READ, ends[0], (uintptr_t)buffer, sizeof(buffer)) != 4 ||
        cos_syscall3(COS_SYS_CLOSE, ends[1], 0, 0) != 0 ||
        cos_syscall3(COS_SYS_POLL, (uintptr_t)&pollfd, 1, 0) != 1 || pollfd.revents != COS_POLLHUP) {
        return 100;
    }
    /* Exit also closes the remaining pipe endpoint. */
    return 31;
}

static volatile uint64_t shared_frame = 0x1256;
static atomic_int signal_seen;
static atomic_int thread_gate;
static atomic_int thread_answer;

static int vm_test(void)
{
    uint8_t *page = mmap(NULL, 4097, COS_PROT_READ | COS_PROT_WRITE,
                         COS_MAP_PRIVATE | COS_MAP_ANONYMOUS, -1, 0);
    if (page == (void *)-1 || page[0] != 0 || page[4096] != 0 ||
        mmap(page, 4096, COS_PROT_READ, COS_MAP_PRIVATE | COS_MAP_ANONYMOUS, -1, 0) !=
            (void *)-1 || errno != COS_EEXIST) {
        return 101;
    }
    page[0] = 1;
    page[4096] = 2;
    if (munmap(page, 3 * 4096) != -1 || errno != COS_EINVAL ||
        page[0] != 1 || page[4096] != 2 || munmap(page, 4097) != 0) {
        return 102;
    }
    uint8_t *readonly = mmap(page, 4096, COS_PROT_READ,
                             COS_MAP_PRIVATE | COS_MAP_ANONYMOUS, -1, 0);
    if (readonly != page || readonly[0] != 0 || munmap(readonly, 4096) != 0) {
        return 103;
    }
    int fd = open("/mmap-test", COS_O_CREAT | COS_O_WRONLY);
    if (fd < 0 || write(fd, "file", 4) != 4 || close(fd) != 0 ||
        (fd = open("/mmap-test", COS_O_RDONLY)) < 0) {
        return 120;
    }
    uint8_t *snapshot = mmap(NULL, 4, COS_PROT_READ | COS_PROT_WRITE, COS_MAP_PRIVATE, fd, 0);
    uint8_t first = 0;
    if (snapshot == (void *)-1 || snapshot[0] != 'f' || snapshot[4] != 0 ||
        mmap(NULL, 5, COS_PROT_READ, COS_MAP_PRIVATE, fd, 0) != (void *)-1 || errno != COS_EINVAL) {
        return 121;
    }
    snapshot[0] = 'X';
    if (read(fd, &first, 1) != 1 || first != 'f' || close(fd) != 0 ||
        unlink("/mmap-test") != 0 || snapshot[0] != 'X' || munmap(snapshot, 4) != 0) {
        return 122;
    }
    return 32;
}

static unsigned int parse_pid(const char *text)
{
    unsigned int value = 0;
    for (; *text >= '0' && *text <= '9'; ++text) {
        value = value * 10 + (unsigned int)(*text - '0');
    }
    return value;
}

static void pid_string(char out[12], unsigned int pid)
{
    char reversed[10];
    size_t digits = 0;
    do {
        reversed[digits++] = (char)('0' + pid % 10);
        pid /= 10;
    } while (pid != 0);
    for (size_t i = 0; i < digits; ++i) {
        out[i] = reversed[digits - i - 1];
    }
    out[digits] = 0;
}

static int exec_target(int argc, const char **argv, const char **envp)
{
    char cwd[64];
    if (argc != 3 || strcmp(argv[1], "token") != 0 ||
        parse_pid(argv[2]) != (unsigned int)getpid() || envp[0] == NULL ||
        strcmp(envp[0], "NATIVE=1") != 0 || envp[1] != NULL ||
        getcwd(cwd, sizeof(cwd)) == NULL || strcmp(cwd, "/fork-dir") != 0 ||
        shared_frame != 0x1256 || write(5, "E", 1) != 1) {
        return 104;
    }
    return 42;
}

static int fork_test(void)
{
    uint8_t *anonymous = mmap(NULL, 4096, COS_PROT_READ | COS_PROT_WRITE,
                              COS_MAP_PRIVATE | COS_MAP_ANONYMOUS, -1, 0);
    if (anonymous == (void *)-1 || mkdir("/fork-dir") != 0 || chdir("/fork-dir") != 0) {
        return 105;
    }
    anonymous[0] = 77;
    int fd = open("file", COS_O_CREAT | COS_O_WRONLY);
    if (fd != 3 || write(fd, "AZ", 2) != 2 || close(fd) != 0 ||
        (fd = open("file", COS_O_RDONLY)) != 3) {
        return 106;
    }
    int32_t ends[2];
    if (pipe(ends) != 0 || ends[0] != 4 || ends[1] != 5) {
        return 107;
    }
    int pid = fork();
    if (pid == 0) {
        shared_frame = 2;
        /* read must split a COW mapping even though the kernel does the store. */
        if (read(fd, anonymous, 1) != 1 || anonymous[0] != 'A' ||
            execve("file", NULL, NULL) != -1 || errno != COS_ENOEXEC) {
            _exit(108);
        }
        char id[12];
        pid_string(id, (unsigned int)getpid());
        const char *args[] = {"exec-child", "token", id, NULL};
        const char *env[] = {"NATIVE=1", NULL};
        execve("/exec-probe", args, env);
        _exit(109);
    }

    uint32_t status;
    char byte;
    if (pid < 0 || waitpid(pid, (uint32_t *)(uintptr_t)0x80200000, 0) != -1 ||
        errno != COS_EFAULT || waitpid(pid, &status, 0) != pid || status != (42u << 8) ||
        waitpid(pid, &status, COS_WNOHANG) != -1 || errno != COS_ECHILD ||
        shared_frame != 0x1256 || anonymous[0] != 77 ||
        read(fd, &byte, 1) != 1 || byte != 'Z' ||
        read(ends[0], &byte, 1) != 1 || byte != 'E' ||
        close(fd) != 0 || close(ends[0]) != 0 || close(ends[1]) != 0 ||
        unlink("file") != 0 || chdir("..") != 0 || rmdir("fork-dir") != 0 ||
        munmap(anonymous, 4096) != 0) {
        return 110;
    }
    return 33;
}

static void on_signal(int signal)
{
    /* Reuse the live context before sigreturn restores the interrupted one. */
    if (sched_yield() == 0) {
        atomic_store(&signal_seen, signal);
    }
}

static bool child_fault(int expected)
{
    int pid = fork();
    if (pid == 0) {
        if (expected == COS_SIGILL) {
            __asm__ volatile (".word 0");
        } else {
            /* A read-only private mapping is not a recoverable COW fault. */
            volatile uint8_t *page = mmap(NULL, 4096, COS_PROT_READ,
                                          COS_MAP_PRIVATE | COS_MAP_ANONYMOUS, -1, 0);
            if (page != (void *)-1) {
                page[0] = 1;
            }
        }
        _exit(1);
    }
    uint32_t status;
    return pid > 0 && waitpid(pid, &status, 0) == pid && status == (uint32_t)expected;
}

static int signal_test(void)
{
    uintptr_t handler = (uintptr_t)on_signal;
    uintptr_t high_alias = handler | (1UL << 32);
    if (cos_syscall3(COS_SYS_SIGACTION, COS_SIGUSR1, handler | 1, handler) != -COS_EINVAL ||
        cos_syscall3(COS_SYS_SIGACTION, COS_SIGUSR1, handler, high_alias) != -COS_EINVAL ||
        set_signal(COS_SIGUSR1, on_signal) != 0 ||
        !registers_preserved(COS_SYS_KILL, getpid(), COS_SIGUSR1, 0) ||
        atomic_load(&signal_seen) != COS_SIGUSR1 ||
        set_signal(COS_SIGKILL, on_signal) != -1 || errno != COS_EINVAL ||
        cos_syscall3(COS_SYS_SIGRETURN, 0, 0, 0) != -COS_EINVAL ||
        kill(INT32_MAX, COS_SIGTERM) != -1 || errno != COS_ESRCH ||
        !child_fault(COS_SIGILL) || !child_fault(COS_SIGSEGV)) {
        return 111;
    }
    int32_t ends[2];
    if (pipe(ends) != 0) {
        return 112;
    }
    int pid = fork();
    if (pid == 0) {
        if (write(ends[1], "R", 1) != 1) {
            _exit(113);
        }
        poll(NULL, 0, -1);
        _exit(114);
    }
    struct cos_pollfd ready = {.fd = ends[0], .events = COS_POLLIN};
    uint32_t status;
    if (pid < 0 || poll(&ready, 1, 500) != 1 ||
        waitpid(pid, &status, COS_WNOHANG) != 0 || kill(pid, COS_SIGTERM) != 0 ||
        waitpid(pid, &status, 0) != pid || status != COS_SIGTERM ||
        close(ends[0]) != 0 || close(ends[1]) != 0) {
        return 115;
    }
    return 34;
}

static int orphan_test(void)
{
    int32_t input[2], report[2];
    if (pipe(input) != 0 || pipe(report) != 0) {
        return 125;
    }
    int pid = fork();
    if (pid == 0) {
        int grandchild = fork();
        if (grandchild == 0) {
            struct cos_pollfd ready = {.fd = input[0], .events = COS_POLLIN};
            char byte;
            if (poll(&ready, 1, 500) != 1 || read(input[0], &byte, 1) != 1 ||
                byte != 'A' || write(report[1], "B", 1) != 1) {
                _exit(126);
            }
            _exit(0);
        }
        _exit(grandchild > 0 ? 43 : 127);
    }
    struct cos_pollfd ready = {.fd = report[0], .events = COS_POLLIN};
    uint32_t status;
    char byte;
    if (pid < 0 || close(report[1]) != 0 || waitpid(pid, &status, 0) != pid ||
        status != (43u << 8) || write(input[1], "A", 1) != 1 || poll(&ready, 1, 500) != 1 ||
        read(report[0], &byte, 1) != 1 || byte != 'B' || poll(&ready, 1, 500) != 1 ||
        (ready.revents & COS_POLLHUP) == 0 || read(report[0], &byte, 1) != 0) {
        return 128;
    }
    return 37;
}

static int thread_body(void *argument)
{
    int pid = *(const int *)argument;
    if (gettid() == pid || getpid() != pid) {
        return 116;
    }
    errno = COS_ENOENT;
    while (atomic_load(&thread_gate) == 0) {
        sched_yield();
    }
    if (errno != COS_ENOENT) {
        return 123;
    }
    atomic_store(&thread_answer, gettid());
    return 29;
}

static int thread_test(void)
{
    uint8_t *stack = mmap(NULL, 4 * 4096, COS_PROT_READ | COS_PROT_WRITE,
                          COS_MAP_PRIVATE | COS_MAP_ANONYMOUS, -1, 0);
    if (stack == (void *)-1 || gettid() != getpid()) {
        return 117;
    }
    int pid = getpid();
    if (thread_create(thread_body, &pid, stack + 4 * 4096 - 8) != -1 || errno != COS_EINVAL) {
        return 117;
    }
    int tid = thread_create(thread_body, &pid, stack + 4 * 4096);
    if (tid <= 0 || tid == pid) {
        return 118;
    }
    bool busy = fork() == -1 && errno == COS_EBUSY &&
                execve("/exec-probe", NULL, NULL) == -1 && errno == COS_EBUSY &&
                munmap(stack, 4 * 4096) == -1 && errno == COS_EBUSY;
    atomic_store(&thread_gate, 1);
    uint32_t status;
    if (!busy || thread_join(tid, (uint32_t *)(uintptr_t)0x80200000) != -1 ||
        errno != COS_EFAULT || thread_join(tid, &status) != 0 || status != 29 ||
        atomic_load(&thread_answer) != tid || thread_join(tid, NULL) != -1 ||
        errno != COS_ESRCH || munmap(stack, 4 * 4096) != 0) {
        return 119;
    }
    return 35;
}

static int idle_member(void *argument)
{
    (void)argument;
    atomic_store(&thread_gate, 1);
    return poll(NULL, 0, -1);
}

static int group_exit_test(void)
{
    uint8_t *stack = mmap(NULL, 4 * 4096, COS_PROT_READ | COS_PROT_WRITE,
                          COS_MAP_PRIVATE | COS_MAP_ANONYMOUS, -1, 0);
    if (stack == (void *)-1 || thread_create(idle_member, NULL, stack + 4 * 4096) <= 0) {
        return 124;
    }
    while (atomic_load(&thread_gate) == 0) {
        sched_yield();
    }
    return 36;
}

int main(int argc, const char **argv, const char **envp)
{
    if (argc == 3 && argv[0] != NULL && argv[0][0] == 'e') {
        return exec_target(argc, argv, envp);
    }
    if (argc != 1 || argv[0] == 0 || argv[1] != 0 || argv[2] != 0 || argv[3] != 0 || argv[4] != 0) {
        return 93;
    }

    switch (argv[0][0]) {
    case 'n':
        return normal();
    case 'p':
        return bad_pointers();
    case 'v':
        return filesystem();
    case 'm':
        return vm_test();
    case 'f':
        return fork_test();
    case 's':
        return signal_test();
    case 'h':
        return thread_test();
    case 'g':
        return group_exit_test();
    case 'o':
        return orphan_test();
    case 'k':
        /* The trap must also ignore the user values of sp, gp and tp. */
        __asm__ volatile ("mv sp, %0\n\tmv gp, %0\n\tmv tp, %0\n\tld zero, 0(%0)\n\tunimp"
                          :: "r"((uintptr_t)0x80200000) : "memory");
        __builtin_unreachable();
    case 'i':
        __asm__ volatile (".word 0");
        return 95;
    case 't': {
        /* No ecall until the loop finishes. The timer must let the kernel peer run. */
        uintptr_t remaining = 24000000;
        __asm__ volatile ("1: addi %0, %0, -1\n\tbnez %0, 1b" : "+r"(remaining) :: "memory");
        return 29;
    }
    default:
        return 96;
    }
}
