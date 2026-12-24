#ifndef COS_UAPI_SYSCALL_H
#define COS_UAPI_SYSCALL_H

/* Native RV64 ABI v1. These numbers are independent of Linux. */
#define COS_ABI_VERSION 1
#define COS_ABI_NOTE_TYPE 1

#define COS_SYS_WRITE 1
#define COS_SYS_EXIT 2
#define COS_SYS_GETPID 3
#define COS_SYS_YIELD 4
#define COS_SYS_OPEN 5
#define COS_SYS_READ 6
#define COS_SYS_CLOSE 7
#define COS_SYS_MKDIR 8
#define COS_SYS_UNLINK 9
#define COS_SYS_RMDIR 10
#define COS_SYS_READDIR 11
#define COS_SYS_PIPE 12
#define COS_SYS_POLL 13
#define COS_SYS_FORK 14
#define COS_SYS_EXECVE 15
#define COS_SYS_WAITPID 16
#define COS_SYS_MMAP 17
#define COS_SYS_MUNMAP 18
#define COS_SYS_KILL 19
#define COS_SYS_SIGACTION 20
#define COS_SYS_SIGRETURN 21
#define COS_SYS_THREAD_CREATE 22
#define COS_SYS_THREAD_EXIT 23
#define COS_SYS_THREAD_JOIN 24
#define COS_SYS_CHDIR 25
#define COS_SYS_GETCWD 26
#define COS_SYS_GETTID 27

#define COS_ENOENT 2
#define COS_ESRCH 3
#define COS_EINTR 4
#define COS_EIO 5
#define COS_E2BIG 7
#define COS_ENOEXEC 8
#define COS_EBADF 9
#define COS_ECHILD 10
#define COS_EAGAIN 11
#define COS_ENOMEM 12
#define COS_EFAULT 14
#define COS_EBUSY 16
#define COS_EEXIST 17
#define COS_ENOTDIR 20
#define COS_EISDIR 21
#define COS_EINVAL 22
#define COS_EMFILE 24
#define COS_ENOSPC 28
#define COS_EROFS 30
#define COS_ERANGE 34
#define COS_EPIPE 32
#define COS_ENAMETOOLONG 36
#define COS_ENOSYS 38
#define COS_ENOTEMPTY 39
#define COS_ERRNO_MAX 4095
#define COS_WRITE_MAX 4096

#endif
