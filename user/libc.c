#include <coslib.h>
#include "syscall.h"

static int leader_errno;

int *cos_errno_location(void)
{
    int *slot;
    __asm__ volatile ("mv %0, tp" : "=r"(slot));
    return slot != NULL ? slot : &leader_errno;
}

static long result(long value)
{
    if (value < 0) {
        errno = (int)-value;
        return -1;
    }
    return value;
}

long read(int fd, void *buffer, size_t size)
{
    return result(cos_syscall3(COS_SYS_READ, (uintptr_t)fd, (uintptr_t)buffer, size));
}

long write(int fd, const void *buffer, size_t size)
{
    return result(cos_syscall3(COS_SYS_WRITE, (uintptr_t)fd, (uintptr_t)buffer, size));
}

int open(const char *path, unsigned int flags)
{
    return (int)result(cos_syscall3(COS_SYS_OPEN, (uintptr_t)path, flags, 0));
}

int close(int fd)
{
    return (int)result(cos_syscall3(COS_SYS_CLOSE, (uintptr_t)fd, 0, 0));
}

int mkdir(const char *path)
{
    return (int)result(cos_syscall3(COS_SYS_MKDIR, (uintptr_t)path, 0, 0));
}

int unlink(const char *path)
{
    return (int)result(cos_syscall3(COS_SYS_UNLINK, (uintptr_t)path, 0, 0));
}

int rmdir(const char *path)
{
    return (int)result(cos_syscall3(COS_SYS_RMDIR, (uintptr_t)path, 0, 0));
}

int readdir(int fd, struct cos_dirent *entry)
{
    return (int)result(cos_syscall3(COS_SYS_READDIR, (uintptr_t)fd, (uintptr_t)entry, 0));
}

int pipe(int32_t ends[2])
{
    return (int)result(cos_syscall3(COS_SYS_PIPE, (uintptr_t)ends, 0, 0));
}

int poll(struct cos_pollfd *fds, size_t count, int timeout)
{
    return (int)result(cos_syscall3(COS_SYS_POLL, (uintptr_t)fds, count, (uintptr_t)timeout));
}

int getpid(void)
{
    return (int)result(cos_syscall3(COS_SYS_GETPID, 0, 0, 0));
}

int gettid(void)
{
    return (int)result(cos_syscall3(COS_SYS_GETTID, 0, 0, 0));
}

int fork(void)
{
    return (int)result(cos_syscall3(COS_SYS_FORK, 0, 0, 0));
}

int execve(const char *path, const char *const argv[], const char *const envp[])
{
    return (int)result(cos_syscall3(COS_SYS_EXECVE, (uintptr_t)path, (uintptr_t)argv,
                                   (uintptr_t)envp));
}

int waitpid(int pid, uint32_t *status, unsigned int flags)
{
    return (int)result(cos_syscall3(COS_SYS_WAITPID, (uintptr_t)pid, (uintptr_t)status, flags));
}

_Noreturn void _exit(int status)
{
    cos_syscall3(COS_SYS_EXIT, (uint8_t)status, 0, 0);
    __builtin_trap();
}

void *mmap(void *address, size_t length, unsigned int prot, unsigned int flags, int fd, size_t offset)
{
    return (void *)(uintptr_t)result(cos_syscall6(COS_SYS_MMAP, (uintptr_t)address, length, prot,
                                                  flags, (uintptr_t)fd, offset));
}

int munmap(void *address, size_t length)
{
    return (int)result(cos_syscall3(COS_SYS_MUNMAP, (uintptr_t)address, length, 0));
}

int kill(int pid, int signal)
{
    return (int)result(cos_syscall3(COS_SYS_KILL, (uintptr_t)pid, (uintptr_t)signal, 0));
}

static _Noreturn void signal_return(void)
{
    cos_syscall3(COS_SYS_SIGRETURN, 0, 0, 0);
    _exit(127);
}

int set_signal(int signal, void (*handler)(int))
{
    long previous = cos_syscall3(COS_SYS_SIGACTION, (uintptr_t)signal, (uintptr_t)handler,
                                 (uintptr_t)signal_return);
    return previous < 0 ? (int)result(previous) : 0;
}

static _Noreturn void thread_return(int status)
{
    cos_syscall3(COS_SYS_THREAD_EXIT, (uint8_t)status, 0, 0);
    __builtin_trap();
}

int thread_create(int (*entry)(void *), void *argument, void *stack_top)
{
    uintptr_t top = (uintptr_t)stack_top;
    if (top < 32) {
        errno = COS_EINVAL;
        return -1;
    }
    uintptr_t slot = top - 16;
    return (int)result(cos_syscall6(COS_SYS_THREAD_CREATE, (uintptr_t)entry, (uintptr_t)argument,
                                   slot, (uintptr_t)thread_return, slot, 0));
}

int thread_join(int tid, uint32_t *status)
{
    return (int)result(cos_syscall3(COS_SYS_THREAD_JOIN, (uintptr_t)tid, (uintptr_t)status, 0));
}

int chdir(const char *path)
{
    return (int)result(cos_syscall3(COS_SYS_CHDIR, (uintptr_t)path, 0, 0));
}

char *getcwd(char *buffer, size_t capacity)
{
    return result(cos_syscall3(COS_SYS_GETCWD, (uintptr_t)buffer, capacity, 0)) < 0 ? NULL : buffer;
}

int sched_yield(void)
{
    return (int)result(cos_syscall3(COS_SYS_YIELD, 0, 0, 0));
}

size_t strlen(const char *text)
{
    size_t size = 0;
    while (text[size] != '\0') {
        ++size;
    }
    return size;
}

int strcmp(const char *a, const char *b)
{
    while (*a != '\0' && *a == *b) {
        ++a;
        ++b;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

int puts(const char *text)
{
    size_t length = strlen(text);
    return write(1, text, length) == (long)length && write(1, "\n", 1) == 1 ? 0 : -1;
}
