/* Single-threaded musl port for the two development tools. All state is
 * private to one process. Only native C-OS requests cross the privilege boundary. */
#include "syscall.h"
#include "virt_devices.h"
#include <cos/fs.h>
#include <cos/process.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <kstat.h>

_Static_assert(O_RDONLY == COS_O_RDONLY && O_WRONLY == COS_O_WRONLY && O_RDWR == COS_O_RDWR,
               "open access bits must match");
_Static_assert(PROT_READ == COS_PROT_READ && PROT_WRITE == COS_PROT_WRITE,
               "mmap permission bits must match");

/* Each live slot owns one native descriptor. The shell passes the console on
 * 0..2. Keep stable tool descriptors when rewinding a read-only input. */
struct descriptor {
    int native;
    int flags;
    off_t offset;
    char path[COS_PATH_MAX];
};
static struct descriptor files[COS_FD_MAX] = {
    {0, O_RDONLY, 0, "/dev/console"},
    {1, O_WRONLY, 0, "/dev/console"},
    {2, O_WRONLY, 0, "/dev/console"},
};

static struct descriptor *lookup(long fd)
{
    return (unsigned long)fd < COS_FD_MAX && files[fd].path[0] ? &files[fd] : NULL;
}

static long raw_open(const char *path, int flags)
{
    return cos_syscall3(COS_SYS_OPEN, (uintptr_t)path, flags, 0);
}

static long raw_close(int fd)
{
    return cos_syscall3(COS_SYS_CLOSE, fd, 0, 0);
}

static long open_file(const char *path, int flags)
{
    if (!path[0]) {
        return -ENOENT;
    }
    if (strnlen(path, COS_PATH_MAX) == COS_PATH_MAX) {
        return -ENAMETOOLONG;
    }
    int mode = flags & O_ACCMODE;
    if (flags & O_CREAT) {
        mode |= COS_O_CREAT;
    }
    if (flags & O_TRUNC) {
        mode |= COS_O_TRUNC;
    }
    if (flags & O_EXCL) {
        mode |= COS_O_EXCL;
    }
    if (flags & O_APPEND) {
        mode |= COS_O_APPEND;
    }
    if (flags & O_DIRECTORY) {
        mode |= COS_O_DIRECTORY;
    }

    long native = raw_open(path, mode);
    if (native < 0) {
        return native;
    }
    for (int i = 0; i < COS_FD_MAX; ++i) {
        if (!lookup(i)) {
            files[i] = (struct descriptor){.native = native, .flags = flags};
            strcpy(files[i].path, path);
            return i;
        }
    }
    raw_close(native);
    return -EMFILE;
}

static long transfer(struct descriptor *file, long op, uintptr_t buf, size_t length)
{
    if (length > (size_t)(LONG_MAX - file->offset)) {
        return -EOVERFLOW;
    }
    size_t done = 0;
    while (done < length) {
        size_t chunk = length - done;
        if (chunk > COS_WRITE_MAX) {
            chunk = COS_WRITE_MAX;
        }
        long n = cos_syscall3(op, file->native, buf + done, chunk);
        if (n < 0) {
            return done ? (long)done : n;
        }
        done += n;
        file->offset += n;
        if ((size_t)n < chunk || (op == COS_SYS_READ && file->native < 3)) {
            break;
        }
    }
    return done;
}

static long vector_io(struct descriptor *file, long op, const struct iovec *vec, int count)
{
    long done = 0;
    for (int i = 0; i < count; ++i) {
        long n = transfer(file, op, (uintptr_t)vec[i].iov_base, vec[i].iov_len);
        if (n < 0) {
            return done ? done : n;
        }
        done += n;
        if ((size_t)n < vec[i].iov_len) {
            break;
        }
    }
    return done;
}

/* v1 has sequential file I/O only. Use a separate cursor for size probes
 * and seeks. These tools operate on small, stable tmpfs inputs. */
static off_t scan(int fd, off_t limit)
{
    char scratch[COS_WRITE_MAX];
    off_t size = 0;
    while (size < limit) {
        size_t chunk = limit - size > COS_WRITE_MAX ? COS_WRITE_MAX : limit - size;
        long n = cos_syscall3(COS_SYS_READ, fd, (uintptr_t)scratch, chunk);
        if (n < 0) {
            return n;
        }
        if (!n) {
            break;
        }
        size += n;
    }
    return size;
}

static long describe(const char *path, struct kstat *st)
{
    long fd = raw_open(path, COS_O_DIRECTORY);
    mode_t mode = S_IFDIR | 0777;
    off_t size = 0;
    if (fd == -ENOTDIR) {
        fd = raw_open(path, COS_O_RDONLY);
        mode = S_IFREG | 0666;
        if (!strcmp(path, "/dev/console") || !strcmp(path, "/dev/ttyS0")) {
            mode = S_IFCHR | 0666;
        } else if (fd >= 0 && st) {
            size = scan(fd, LONG_MAX);
        }
    }
    if (fd < 0) {
        return fd;
    }
    raw_close(fd);
    if (size < 0) {
        return size;
    }
    if (st) {
        ino_t ino = 1;
        for (const unsigned char *p = (const unsigned char *)path; *p; ++p) {
            ino = ino * 33 + *p;
        }
        *st = (struct kstat){.st_dev = 1,
                             .st_ino = ino,
                             .st_mode = mode,
                             .st_nlink = 1,
                             .st_size = size,
                             .st_blksize = 4096,
                             .st_mtime_sec = 1};
    }
    return 0;
}

static long seek_file(struct descriptor *file, off_t offset, int whence)
{
    off_t base = 0;
    if (whence == SEEK_CUR) {
        base = file->offset;
    } else if (whence == SEEK_END) {
        struct kstat st;
        long error = describe(file->path, &st);
        if (error) {
            return error;
        }
        base = st.st_size;
    } else if (whence != SEEK_SET) {
        return -EINVAL;
    }
    if (offset < -base || offset > LONG_MAX - base) {
        return -EINVAL;
    }
    off_t target = base + offset;
    if (target == file->offset) {
        return target;
    }
    if ((file->flags & O_ACCMODE) != O_RDONLY || file->native < 3) {
        return -ESPIPE;
    }
    long fd = raw_open(file->path, COS_O_RDONLY);
    if (fd < 0) {
        return fd;
    }
    off_t moved = scan(fd, target);
    if (moved != target) {
        raw_close(fd);
        return moved < 0 ? moved : -EINVAL;
    }
    raw_close(file->native);
    file->native = fd;
    file->offset = target;
    return target;
}

static long terminal(int fd, long request, void *arg)
{
    static struct termios tty = {.c_cflag = CS8 | CREAD | B38400, .c_cc[VERASE] = 127};
    if (fd > 2) {
        return -ENOTTY;
    }
    switch (request) {
    case TIOCGWINSZ:
        *(struct winsize *)arg = (struct winsize){.ws_row = 24, .ws_col = 80};
        return 0;
    case TCGETS:
        *(struct termios *)arg = tty;
        return 0;
    case TCSETS:
    case TCSETSW:
    case TCSETSF:
        tty = *(struct termios *)arg;
        return 0;
    default:
        return -ENOTTY;
    }
}

static long wait_io(struct pollfd *fds, size_t count, const struct timespec *ts)
{
    if (count > COS_POLL_MAX) {
        return -EINVAL;
    }
    long ms = -1;
    if (ts) {
        if (ts->tv_nsec < 0 || ts->tv_nsec >= 1000000000 || ts->tv_sec < 0 ||
            ts->tv_sec > (INT_MAX - 1000) / 1000) {
            return -EINVAL;
        }
        ms = ts->tv_sec * 1000 + (ts->tv_nsec + 999999) / 1000000;
    }
    struct cos_pollfd native[COS_POLL_MAX];
    for (size_t i = 0; i < count; ++i) {
        struct descriptor *file = lookup(fds[i].fd);
        native[i].fd = file ? file->native : -1;
        native[i].events = ((fds[i].events & POLLIN) ? COS_POLLIN : 0) |
                           ((fds[i].events & POLLOUT) ? COS_POLLOUT : 0);
        native[i].revents = 0;
    }
    long ready = cos_syscall3(COS_SYS_POLL, (uintptr_t)native, count, ms);
    for (size_t i = 0; ready >= 0 && i < count; ++i) {
        int state = native[i].revents;
        fds[i].revents =
            ((state & COS_POLLIN) ? POLLIN : 0) | ((state & COS_POLLOUT) ? POLLOUT : 0) |
            ((state & COS_POLLERR) ? POLLERR : 0) | ((state & COS_POLLHUP) ? POLLHUP : 0) |
            ((state & COS_POLLNVAL) ? POLLNVAL : 0);
    }
    return ready;
}

long cos_dispatch(long n, long a, long b, long c, long d, long e, long f)
{
    switch (n) {
    case SYS_exit_group:
    case SYS_exit:
        return cos_syscall3(COS_SYS_EXIT, a & 255, 0, 0);
    case SYS_set_tid_address:
    case SYS_gettid:
        return cos_syscall3(COS_SYS_GETTID, 0, 0, 0);
    case SYS_getpid:
        return cos_syscall3(COS_SYS_GETPID, 0, 0, 0);
    case SYS_getuid:
    case SYS_getgid:
    case SYS_geteuid:
    case SYS_getegid:
        return 0;
    case SYS_getcwd:
        return cos_syscall3(COS_SYS_GETCWD, a, b, 0);
    case SYS_chdir:
        return cos_syscall3(COS_SYS_CHDIR, a, 0, 0);
    case SYS_openat:
        return a == AT_FDCWD ? open_file((const char *)b, c) : -ENOSYS;
    case SYS_unlinkat:
        return a == AT_FDCWD
                   ? cos_syscall3(c & AT_REMOVEDIR ? COS_SYS_RMDIR : COS_SYS_UNLINK, b, 0, 0)
                   : -ENOSYS;
    case SYS_newfstatat:
    case SYS_faccessat:
        return a == AT_FDCWD
                   ? describe((const char *)b, n == SYS_faccessat ? NULL : (struct kstat *)c)
                   : -ENOSYS;
    case SYS_ppoll:
        return wait_io((struct pollfd *)a, b, (const struct timespec *)c);
    case SYS_nanosleep:
        return wait_io(NULL, 0, (const struct timespec *)a);
    case SYS_clock_gettime: {
        /* virt exposes the TIME counter to U-mode. No wall clock in ABI v1. */
        if (a != CLOCK_MONOTONIC && a != CLOCK_REALTIME) {
            return -EINVAL;
        }
        uint64_t ticks;
        __asm__ volatile("rdtime %0" : "=r"(ticks));
        *(struct timespec *)b = (struct timespec){
            .tv_sec = ticks / VIRT_TIMER_HZ,
            .tv_nsec = ticks % VIRT_TIMER_HZ * 1000000000 / VIRT_TIMER_HZ,
        };
        return 0;
    }
    case SYS_brk:
        /* A constant break forces mallocng to use anonymous mappings. */
        return 0;
    case SYS_mmap:
        if (a || d != (MAP_PRIVATE | MAP_ANONYMOUS) || e != -1 || f ||
            (c != PROT_READ && c != (PROT_READ | PROT_WRITE))) {
            return -ENOSYS;
        }
        return cos_syscall6(COS_SYS_MMAP, 0, b, c, COS_MAP_ANONYMOUS | COS_MAP_PRIVATE, -1, 0);
    case SYS_munmap:
        return cos_syscall3(COS_SYS_MUNMAP, a, b, 0);
    }
    struct descriptor *file = lookup(a);
    switch (n) {
    case SYS_close:
        if (!file) {
            return -EBADF;
        }
        file->path[0] = 0;
        return raw_close(file->native);
    case SYS_read:
    case SYS_write:
        return file ? transfer(file, n == SYS_read ? COS_SYS_READ : COS_SYS_WRITE, b, c) : -EBADF;
    case SYS_readv:
    case SYS_writev:
        return file ? vector_io(file, n == SYS_readv ? COS_SYS_READ : COS_SYS_WRITE,
                                (const struct iovec *)b, c)
                    : -EBADF;
    case SYS_lseek:
        return file ? seek_file(file, b, c) : -EBADF;
    case SYS_fstat:
        return file ? describe(file->path, (struct kstat *)b) : -EBADF;
    case SYS_ioctl:
        return file ? terminal(file->native, b, (void *)c) : -EBADF;
    case SYS_fcntl:
        if (!file) {
            return -EBADF;
        }
        if (b == F_GETFL) {
            return file->flags;
        }
        return b == F_GETFD ? 0 : -ENOSYS;
    default:
        return -ENOSYS;
    }
}
