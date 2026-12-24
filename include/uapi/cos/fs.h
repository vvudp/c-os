#ifndef COS_UAPI_FS_H
#define COS_UAPI_FS_H

#include <stdint.h>

#define COS_NAME_MAX 63
#define COS_PATH_MAX 256
#define COS_FD_MAX 32
#define COS_POLL_MAX 16

#define COS_O_RDONLY 0
#define COS_O_WRONLY 1
#define COS_O_RDWR 2
#define COS_O_ACCMODE 3
#define COS_O_CREAT 4
#define COS_O_EXCL 8
#define COS_O_TRUNC 16
#define COS_O_APPEND 32
#define COS_O_DIRECTORY 64

#define COS_DT_FILE 1
#define COS_DT_DIR 2
#define COS_DT_DEVICE 3

#define COS_POLLIN 1
#define COS_POLLOUT 2
#define COS_POLLERR 4
#define COS_POLLHUP 8
#define COS_POLLNVAL 16

struct cos_dirent {
    uint32_t type;
    char name[COS_NAME_MAX + 1];
};

struct cos_pollfd {
    int32_t fd;
    uint16_t events;
    uint16_t revents;
};

#endif
