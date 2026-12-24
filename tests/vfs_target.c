#include <cos/cpu.h>
#include <cos/heap.h>
#include <cos/memory.h>
#include <cos/sched.h>
#include <cos/vfs.h>
#include <uapi/cos/syscall.h>

static bool open_error(struct vfs *vfs, const char *path, unsigned int flags, int64_t expected)
{
    struct file *file = NULL;
    int64_t error = vfs_open(vfs, path, flags, &file);
    vfs_file_put(file);
    return error == expected;
}

static bool test_file_lifetime(struct vfs *vfs)
{
    struct file *writer = NULL;
    struct file *reader = NULL;
    struct file *append = NULL;
    struct file *replacement = NULL;
    struct file *truncated = NULL;
    char bytes[8] = {0};
    bool passed = vfs_open(vfs, "/a/base", COS_O_CREAT | COS_O_RDWR, &writer) == 0 &&
                  open_error(vfs, "/a/base", COS_O_CREAT | COS_O_EXCL, -COS_EEXIST) &&
                  vfs_write(writer, "old", 3) == 3 &&
                  vfs_open(vfs, "//a/./base", COS_O_RDONLY, &reader) == 0 &&
                  vfs_open(vfs, "/a/base", COS_O_WRONLY | COS_O_APPEND, &append) == 0 &&
                  vfs_write(append, "!", 1) == 1 &&
                  vfs_read(reader, bytes, 2) == 2 && memcmp(bytes, "ol", 2) == 0 &&
                  vfs_remove(vfs, "/a/base", false) == 0 &&
                  open_error(vfs, "/a/base", 0, -COS_ENOENT) &&
                  vfs_open(vfs, "/a/base", COS_O_CREAT | COS_O_RDWR, &replacement) == 0 &&
                  vfs_read(replacement, bytes, sizeof(bytes)) == 0 &&
                  vfs_write(replacement, "new", 3) == 3 &&
                  vfs_open(vfs, "/a/base", COS_O_RDWR | COS_O_TRUNC, &truncated) == 0 &&
                  vfs_read(truncated, bytes, sizeof(bytes)) == 0 &&
                  vfs_write(replacement, "x", 1) == 1 &&
                  vfs_read(truncated, bytes, sizeof(bytes)) == 4 &&
                  memcmp(bytes, "\0\0\0x", 4) == 0 &&
                  vfs_read(reader, bytes, sizeof(bytes)) == 2 && memcmp(bytes, "d!", 2) == 0 &&
                  vfs_write(writer, bytes, 65536) == -COS_ENOSPC &&
                  vfs_write(reader, bytes, 1) == -COS_EBADF;
    vfs_file_put(truncated);
    vfs_file_put(replacement);
    vfs_file_put(append);
    vfs_file_put(reader);
    vfs_file_put(writer);
    return passed;
}

static bool test_mounts(struct vfs *vfs)
{
    struct file *covered = NULL;
    struct file *inner = NULL;
    struct file *above = NULL;
    struct file *dir = NULL;
    struct cos_dirent entry;
    bool passed = vfs_mkdir(vfs, "/a/m") == 0 &&
                  vfs_open(vfs, "/a/m/old", COS_O_CREAT, &covered) == 0 &&
                  vfs_mount(vfs, "/a/m", &tmpfs_ops) == 0 &&
                  open_error(vfs, "/a/m/old", 0, -COS_ENOENT) &&
                  vfs_open(vfs, "/a/m/../base", 0, &above) == 0 &&
                  vfs_open(vfs, "/a/m/new", COS_O_CREAT, &inner) == 0 &&
                  vfs_open(vfs, "/a/m/", COS_O_DIRECTORY, &dir) == 0 &&
                  vfs_readdir(dir, &entry) == 1 && entry.type == COS_DT_FILE &&
                  memcmp(entry.name, "new", 4) == 0 && vfs_readdir(dir, &entry) == 0 &&
                  vfs_read(dir, &entry, 1) == -COS_EISDIR &&
                  vfs_unmount(vfs, "/a/m") == -COS_EBUSY &&
                  vfs_unmount(vfs, "/") == -COS_EBUSY &&
                  vfs_remove(vfs, "/a/m", true) == -COS_EBUSY &&
                  vfs_remove(vfs, "/a", true) == -COS_ENOTEMPTY;
    vfs_file_put(dir);
    vfs_file_put(above);
    vfs_file_put(inner);
    vfs_file_put(covered);
    return vfs_unmount(vfs, "/a/m") == 0 && open_error(vfs, "/a/m/old", 0, 0) && passed;
}

static bool test_fds(struct vfs *vfs)
{
    struct fd_table table = {0};
    bool passed = true;
    for (unsigned int i = 0; i < COS_FD_MAX; ++i) {
        if (fd_open(&table, vfs, "/a/base", COS_O_RDONLY) != i) {
            passed = false;
            break;
        }
    }
    int32_t ends[2];
    passed = passed && fd_open(&table, vfs, "/new", COS_O_CREAT) == -COS_EMFILE &&
             open_error(vfs, "/new", 0, -COS_ENOENT) && fd_close(&table, 0) == 0 &&
             fd_pipe(&table, ends) == -COS_EMFILE &&
             fd_open(&table, vfs, "/missing/path", 0) == -COS_ENOENT &&
             fd_open(&table, vfs, "/a/base", 0) == 0 && fd_close(&table, UINT64_MAX) == -COS_EBADF;
    fd_close_all(&table);
    return passed;
}

static int64_t reject_file(struct inode *inode)
{
    (void)inode;
    return -COS_ENOMEM;
}

static bool test_allocation_failure(struct vfs *vfs)
{
    static const struct fs_ops rejecting = {.mutable = true, .create_file = reject_file};
    if (vfs_mkdir(vfs, "/fail") != 0 || vfs_mount(vfs, "/fail", &rejecting) != 0) {
        return false;
    }
    struct fd_table table = {0};
    bool passed = fd_open(&table, vfs, "/fail/file", COS_O_CREAT) == -COS_ENOMEM &&
                  open_error(vfs, "/fail/file", 0, -COS_ENOENT) &&
                  fd_open(&table, vfs, "/a/base", 0) == 0;
    fd_close_all(&table);
    return vfs_unmount(vfs, "/fail") == 0 && passed;
}

static bool test_pipe(void)
{
    struct fd_table table = {0};
    int32_t ends[2];
    if (fd_pipe(&table, ends) != 0) {
        return false;
    }
    struct file *reader = fd_get(&table, (uint64_t)ends[0]);
    struct file *writer = fd_get(&table, (uint64_t)ends[1]);
    uint8_t bytes[4096] = {1, 2};
    bool passed = reader != NULL && writer != NULL &&
                  vfs_poll(reader, COS_POLLIN) == 0 &&
                  vfs_poll(writer, COS_POLLOUT) == COS_POLLOUT &&
                  vfs_read(reader, bytes + 2, 2) == -COS_EAGAIN &&
                  vfs_write(writer, bytes, sizeof(bytes)) == sizeof(bytes) &&
                  vfs_poll(writer, COS_POLLOUT) == 0 && vfs_write(writer, bytes, 1) == -COS_EAGAIN &&
                  vfs_poll(reader, COS_POLLIN) == COS_POLLIN &&
                  vfs_read(reader, bytes + 2, 2) == 2 && bytes[2] == 1 && bytes[3] == 2 &&
                  vfs_write(writer, bytes, 1) == 1 &&
                  fd_close(&table, (uint64_t)ends[1]) == 0;

    vfs_file_put(writer);
    passed = passed && vfs_poll(reader, COS_POLLIN) == (COS_POLLIN | COS_POLLHUP) &&
             vfs_read(reader, bytes, sizeof(bytes)) == sizeof(bytes) - 1 &&
             vfs_read(reader, bytes, 1) == 0;
    vfs_file_put(reader);
    fd_close_all(&table);

    if (fd_pipe(&table, ends) != 0) {
        return false;
    }
    writer = fd_get(&table, (uint64_t)ends[1]);
    passed = passed && writer != NULL && fd_close(&table, (uint64_t)ends[0]) == 0 &&
             vfs_write(writer, bytes, 1) == -COS_EPIPE &&
             vfs_poll(writer, COS_POLLOUT) == COS_POLLERR;
    vfs_file_put(writer);
    fd_close_all(&table);
    return passed;
}

struct append_worker {
    struct vfs *vfs;
    atomic_bool *valid;
    char value;
};

static void append_records(void *context)
{
    struct append_worker *worker = context;
    struct file *file = NULL;
    char record[4] = {worker->value, worker->value, worker->value, worker->value};
    bool worked = vfs_open(worker->vfs, "/append", COS_O_WRONLY | COS_O_APPEND, &file) == 0;
    for (unsigned int i = 0; worked && i < 32; ++i) {
        worked = vfs_write(file, record, sizeof(record)) == sizeof(record);
    }
    if (!worked) {
        atomic_store(worker->valid, false);
    }
    vfs_file_put(file);
}

static bool test_parallel_append(struct vfs *vfs)
{
    struct file *reader = NULL;
    if (vfs_open(vfs, "/append", COS_O_CREAT | COS_O_RDONLY, &reader) != 0) {
        return false;
    }
    const struct task *task = thread_current()->task;
    bool enabled = sched_lock();
    size_t initial = task->thread_count;
    sched_unlock(enabled);
    atomic_bool valid = true;
    struct append_worker workers[] = {{vfs, &valid, 'a'}, {vfs, &valid, 'b'}};
    unsigned int other = (cpu_online_mask() & 2) != 0 ? 1 : cpu_index();
    bool created = thread_create_on(cpu_index(), append_records, &workers[0]) &&
                   thread_create_on(other, append_records, &workers[1]);
    for (;;) {
        thread_yield();
        enabled = sched_lock();
        bool reaped = task->thread_count == initial;
        sched_unlock(enabled);
        if (reaped) {
            break;
        }
    }

    size_t counts[2] = {0};
    char record[4];
    int64_t length;
    bool passed = created && atomic_load(&valid);
    while ((length = vfs_read(reader, record, sizeof(record))) > 0) {
        if (length != sizeof(record) || (record[0] != 'a' && record[0] != 'b') ||
            record[0] != record[1] || record[0] != record[2] || record[0] != record[3]) {
            passed = false;
            break;
        }
        ++counts[record[0] == 'b'];
    }
    vfs_file_put(reader);
    return passed && length == 0 && counts[0] == 32 && counts[1] == 32;
}

bool vfs_target_test(void)
{
    size_t pages = page_free_count();
    struct heap_stats before, after;
    kheap_read_stats(&before);
    struct vfs vfs = {0};
    if (vfs_mount(&vfs, "/", &tmpfs_ops) != 0) {
        return false;
    }
    char long_name[COS_NAME_MAX + 2];
    memset(long_name, 'x', sizeof(long_name) - 1);
    long_name[sizeof(long_name) - 1] = '\0';
    bool passed = vfs_mkdir(&vfs, "/a/") == 0 && vfs_mkdir(&vfs, "/a") == -COS_EEXIST &&
                  vfs_mkdir(&vfs, long_name) == -COS_ENAMETOOLONG &&
                  test_file_lifetime(&vfs) &&
                  open_error(&vfs, "/a/base/..", 0, -COS_ENOTDIR) &&
                  open_error(&vfs, "/a/missing/", COS_O_CREAT, -COS_ENOENT) &&
                  test_mounts(&vfs) && test_fds(&vfs) && test_allocation_failure(&vfs) &&
                  test_pipe() && test_parallel_append(&vfs) &&
                  vfs_mkdir(vfs_system(), "/dev/nope") == -COS_EROFS;
    bool unmounted = vfs_unmount(&vfs, "/") == 0;
    kheap_read_stats(&after);
    return passed && unmounted && page_free_count() == pages &&
           before.live_objects == after.live_objects && before.live_bytes == after.live_bytes;
}
