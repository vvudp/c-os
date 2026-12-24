#ifndef COS_LIBC_H
#define COS_LIBC_H

#include <cos/fs.h>
#include <cos/process.h>
#include <stddef.h>

int *cos_errno_location(void);
#define errno (*cos_errno_location())

long read(int fd, void *buffer, size_t size);
long write(int fd, const void *buffer, size_t size);
int open(const char *path, unsigned int flags);
int close(int fd);
int mkdir(const char *path);
int unlink(const char *path);
int rmdir(const char *path);
int readdir(int fd, struct cos_dirent *entry);
int pipe(int32_t ends[2]);
int poll(struct cos_pollfd *fds, size_t count, int timeout);
int getpid(void);
int gettid(void);
int fork(void);
int execve(const char *path, const char *const argv[], const char *const envp[]);
int waitpid(int pid, uint32_t *status, unsigned int flags);
_Noreturn void _exit(int status);
void *mmap(void *address, size_t length, unsigned int prot, unsigned int flags, int fd, size_t offset);
int munmap(void *address, size_t length);
int kill(int pid, int signal);
int set_signal(int signal, void (*handler)(int));
int thread_create(int (*entry)(void *), void *argument, void *stack_top);
int thread_join(int tid, uint32_t *status);
int chdir(const char *path);
char *getcwd(char *buffer, size_t capacity);
int sched_yield(void);
int puts(const char *text);
int strcmp(const char *a, const char *b);
size_t strlen(const char *text);

#endif
