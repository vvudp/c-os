#include "process_internal.h"

#include <cos/cpu.h>
#include <cos/memory.h>
#include <cos/irq.h>
#include <cos/sched.h>
#include <cos/timer.h>
#include <uapi/cos/syscall.h>

_Static_assert(sizeof(struct cos_dirent) == 68, "dirent ABI size");
_Static_assert(sizeof(struct cos_pollfd) == 8, "pollfd ABI size");

static int64_t file_io(struct user_process *process, const uint64_t args[6], bool write)
{
    struct file *file = fd_get(&process->files, args[0]);
    if (file == NULL) {
        return -COS_EBADF;
    }
    int64_t result = -COS_EINVAL;
    if (args[2] <= COS_WRITE_MAX) {
        size_t length = (size_t)args[2];
        uint8_t buffer[COS_WRITE_MAX];
        enum copy_direction direction = write ? COPY_IN : VALIDATE_OUTPUT;
        if (!process_buffer(process, args[1], buffer, length, direction)) {
            result = -COS_EFAULT;
        } else if (write) {
            result = vfs_write(file, buffer, length);
        } else {
            result = vfs_read(file, buffer, length);
            if (result > 0 && !process_buffer(process, args[1], buffer, (size_t)result, COPY_OUT)) {
                result = -COS_EFAULT;
            }
        }
    }
    vfs_file_put(file);
    return result;
}

static int64_t read_directory(struct user_process *process, uint64_t fd, uint64_t address)
{
    struct file *file = fd_get(&process->files, fd);
    if (file == NULL) {
        return -COS_EBADF;
    }
    struct cos_dirent entry;
    int64_t result = -COS_EFAULT;
    if (process_buffer(process, address, NULL, sizeof(entry), VALIDATE_OUTPUT)) {
        result = vfs_readdir(file, &entry);
        if (result > 0 && !process_buffer(process, address, &entry, sizeof(entry), COPY_OUT)) {
            result = -COS_EFAULT;
        }
    }
    vfs_file_put(file);
    return result;
}

static int64_t open_pipe(struct user_process *process, uint64_t address)
{
    int32_t ends[2];
    if (!process_buffer(process, address, NULL, sizeof(ends), VALIDATE_OUTPUT)) {
        return -COS_EFAULT;
    }
    int64_t result = fd_pipe(&process->files, ends);
    if (result == 0 && !process_buffer(process, address, ends, sizeof(ends), COPY_OUT)) {
        fd_close(&process->files, (uint64_t)ends[0]);
        fd_close(&process->files, (uint64_t)ends[1]);
        return -COS_EFAULT;
    }
    return result;
}

static size_t collect_ready(struct user_process *process, struct cos_pollfd records[], size_t count)
{
    size_t ready = 0;
    for (size_t i = 0; i < count; ++i) {
        records[i].revents = 0;
        if (records[i].fd >= 0) {
            struct file *file = fd_get(&process->files, (uint64_t)records[i].fd);
            if (file == NULL) {
                records[i].revents = COS_POLLNVAL;
            } else {
                records[i].revents = vfs_poll(file, records[i].events);
                vfs_file_put(file);
            }
        }
        ready += records[i].revents != 0;
    }
    return ready;
}

static int64_t poll_files(struct user_thread *thread, const uint64_t args[6])
{
    struct user_process *process = thread->process;
    if (args[1] > COS_POLL_MAX || (args[2] > INT32_MAX && args[2] != UINT64_MAX)) {
        return -COS_EINVAL;
    }
    struct cos_pollfd records[COS_POLL_MAX];
    size_t count = (size_t)args[1];
    size_t bytes = count * sizeof(records[0]);
    if (!process_buffer(process, args[0], NULL, bytes, VALIDATE_OUTPUT) ||
        !process_buffer(process, args[0], records, bytes, COPY_IN)) {
        return -COS_EFAULT;
    }

    bool finite = args[2] != UINT64_MAX;
    uint64_t start = 0;
    uint64_t ticks = 0;
    if (finite && args[2] != 0) {
        if (process->memory.timer_hz == 0 || process->memory.timer_hz > (UINT64_MAX - 999) / args[2] ||
            !timer_read(&start)) {
            return -COS_EINVAL;
        }
        ticks = (process->memory.timer_hz * args[2] + 999) / 1000;
    }

    size_t ready;
    for (;;) {
        ready = collect_ready(process, records, count);
        if (ready != 0 || args[2] == 0) {
            break;
        }
        if (finite) {
            uint64_t now;
            if (!timer_read(&now)) {
                return -COS_EIO;
            }
            if (now - start >= ticks) {
                break;
            }
        }
        if (process_interrupted(thread)) {
            return -COS_EINTR;
        }
        if (!thread_wait_tick()) {
            thread_yield();
            if (!sched_local_ready()) {
                cpu_wait_interrupt();
            }
        }
    }
    if (!process_buffer(process, args[0], records, bytes, COPY_OUT)) {
        return -COS_EFAULT;
    }
    return (int64_t)ready;
}

static int64_t path_operation(struct user_process *process, uint64_t number, const uint64_t args[6])
{
    char path[COS_PATH_MAX];
    size_t size;
    int64_t result = process_string(process, args[0], path, sizeof(path), &size);
    if (result != 0) {
        return result;
    }
    struct vfs *vfs = vfs_system();
    struct file *cwd = process_cwd_get(process);
    switch (number) {
    case COS_SYS_OPEN:
        result = args[1] > UINT32_MAX ? -COS_EINVAL :
                 fd_open_at(&process->files, vfs, cwd, path, (unsigned int)args[1]);
        break;
    case COS_SYS_MKDIR:
        result = vfs_mkdir_at(vfs, cwd, path);
        break;
    case COS_SYS_CHDIR: {
        struct file *next = NULL;
        result = vfs_open_at(vfs, cwd, path, COS_O_DIRECTORY, &next);
        if (result == 0) {
            bool enabled = irq_local_save();
            struct file *previous = process->cwd;
            process->cwd = next;
            irq_local_restore(enabled);
            vfs_file_put(previous);
        }
        break;
    }
    default:
        result = vfs_remove_at(vfs, cwd, path, number == COS_SYS_RMDIR);
        break;
    }
    vfs_file_put(cwd);
    return result;
}

static int64_t current_directory(struct user_process *process, uint64_t buffer, uint64_t capacity)
{
    char path[COS_PATH_MAX];
    struct file *cwd = process_cwd_get(process);
    int64_t result = vfs_cwd_path(vfs_system(), cwd, path);
    vfs_file_put(cwd);
    if (result < 0) {
        return result;
    }
    size_t length = 0;
    while (path[length] != 0) {
        ++length;
    }
    if (length + 1 > capacity) {
        return -COS_ERANGE;
    }
    return process_buffer(process, buffer, path, length + 1, COPY_OUT)
               ? (int64_t)(length + 1) : -COS_EFAULT;
}

int64_t process_file_syscall(struct user_thread *thread, uint64_t number,
                             const uint64_t args[6])
{
    struct user_process *process = thread->process;
    switch (number) {
    case COS_SYS_WRITE:
    case COS_SYS_READ:
        return file_io(process, args, number == COS_SYS_WRITE);
    case COS_SYS_OPEN:
    case COS_SYS_MKDIR:
    case COS_SYS_UNLINK:
    case COS_SYS_RMDIR:
    case COS_SYS_CHDIR:
        return path_operation(process, number, args);
    case COS_SYS_CLOSE:
        return fd_close(&process->files, args[0]);
    case COS_SYS_READDIR:
        return read_directory(process, args[0], args[1]);
    case COS_SYS_PIPE:
        return open_pipe(process, args[0]);
    case COS_SYS_POLL:
        return poll_files(thread, args);
    case COS_SYS_GETCWD:
        return current_directory(process, args[0], args[1]);
    default:
        return -COS_ENOSYS;
    }
}
