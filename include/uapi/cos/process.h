#ifndef COS_UAPI_PROCESS_H
#define COS_UAPI_PROCESS_H

#define COS_PROT_READ 1
#define COS_PROT_WRITE 2
#define COS_MAP_PRIVATE 1
#define COS_MAP_ANONYMOUS 2
#define COS_WNOHANG 1

#define COS_SIGINT 2
#define COS_SIGILL 4
#define COS_SIGKILL 9
#define COS_SIGUSR1 10
#define COS_SIGSEGV 11
#define COS_SIGTERM 15
#define COS_SIG_DFL 0
#define COS_SIG_IGN 1

#define COS_WIFEXITED(status) (((status) & 0xffu) == 0)
#define COS_WEXITSTATUS(status) (((status) >> 8) & 0xffu)
#define COS_WTERMSIG(status) ((status) & 0xffu)

#endif
