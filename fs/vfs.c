#include "internal.h"

#include <cos/heap.h>
#include <cos/memory.h>
#include <uapi/cos/syscall.h>

_Static_assert(COS_FD_MAX <= 32, "fd reservation mask width");

struct location {
    struct mount *mount;
    struct dentry *entry;
};

static struct vfs system_vfs;

struct vfs *vfs_system(void)
{
    return &system_vfs;
}

static void retain(atomic_uint *refs)
{
    unsigned int old = atomic_fetch_add_explicit(refs, 1, memory_order_relaxed);
    if (old == 0 || old == (unsigned int)-1) {
        __builtin_trap();
    }
}

static bool last(atomic_uint *refs)
{
    unsigned int old = atomic_fetch_sub_explicit(refs, 1, memory_order_acq_rel);
    if (old == 0) {
        __builtin_trap();
    }
    return old == 1;
}

static void super_put(struct superblock *super)
{
    if (last(&super->refs)) {
        kfree(super);
    }
}

static void inode_put(struct inode *inode)
{
    if (last(&inode->refs)) {
        if (inode->ops != NULL && inode->ops->release != NULL) {
            inode->ops->release(inode->object);
        }
        super_put(inode->super);
        kfree(inode);
    }
}

static void dentry_put(struct dentry *entry)
{
    if (last(&entry->refs)) {
        inode_put(entry->inode);
        kfree(entry);
    }
}

static int64_t new_entry(struct superblock *super, const char *name, unsigned int type,
                         struct dentry **result)
{
    struct inode *inode = kmalloc(sizeof(*inode));
    struct dentry *entry = kmalloc(sizeof(*entry));
    if (inode == NULL || entry == NULL) {
        kfree(inode);
        kfree(entry);
        return -COS_ENOMEM;
    }

    *inode = (struct inode){.refs = 1, .super = super, .type = type};
    retain(&super->refs);
    if (type == COS_DT_FILE) {
        int64_t error = super->ops->create_file(inode);
        if (error != 0) {
            inode_put(inode);
            kfree(entry);
            return error;
        }
    }

    *entry = (struct dentry){.refs = 1, .inode = inode};
    for (size_t i = 0; name[i] != '\0'; ++i) {
        entry->name[i] = name[i];
    }
    *result = entry;
    return 0;
}

static void mount_put(struct mount *mount)
{
    if (!last(&mount->refs)) {
        return;
    }

    /* At final release there are no open files or child mounts. */
    struct dentry *entry = mount->root;
    while (entry != NULL) {
        if (entry->children != NULL) {
            entry = entry->children;
        } else {
            struct dentry *parent = entry->parent;
            if (parent != NULL) {
                parent->children = entry->next;
            }
            dentry_put(entry);
            entry = parent;
        }
    }
    if (mount->parent != NULL) {
        dentry_put(mount->covered);
        mount_put(mount->parent);
    }
    super_put(mount->super);
    kfree(mount);
}

static bool equal_name(const char *left, const char *right)
{
    while (*left != '\0' && *left == *right) {
        ++left;
        ++right;
    }
    return *left == *right;
}

static struct dentry **child_link(struct dentry *parent, const char *name)
{
    struct dentry **link = &parent->children;
    while (*link != NULL && !equal_name((*link)->name, name)) {
        link = &(*link)->next;
    }
    return link;
}

static struct mount *covering(const struct vfs *vfs, struct location at)
{
    for (struct mount *mount = vfs->mounts; mount != NULL; mount = mount->next) {
        if (mount->parent == at.mount && mount->covered == at.entry) {
            return mount;
        }
    }
    return NULL;
}

static void ascend(struct location *at)
{
    if (at->entry == at->mount->root && at->mount->parent != NULL) {
        at->entry = at->mount->covered;
        at->mount = at->mount->parent;
    }
    if (at->entry->parent != NULL) {
        at->entry = at->entry->parent;
    }
}

/* The namespace lock protects all locations and borrowed parent pointers. */
static int64_t walk(struct vfs *vfs, const struct file *cwd, const char *path, struct location *at, char *leaf,
                    bool *trailing)
{
    if (path == NULL || *path == '\0' || vfs->root == NULL) {
        return -COS_ENOENT;
    }
    size_t length = 0;
    while (length < COS_PATH_MAX && path[length] != '\0') {
        ++length;
    }
    if (length == COS_PATH_MAX) {
        return -COS_ENAMETOOLONG;
    }
    *trailing = path[length - 1] == '/';
    *at = (struct location){vfs->root, vfs->root->root};
    if (*path != '/' && cwd != NULL) {
        if (cwd->vfs != vfs || cwd->dentry->inode->type != COS_DT_DIR) {
            return -COS_ENOTDIR;
        }
        *at = (struct location){cwd->mount, cwd->dentry};
        if (at->entry->parent == NULL && at->entry != at->mount->root) {
            return -COS_ENOENT;
        }
    }
    while (*path == '/') {
        ++path;
    }
    if (*path == '\0' && leaf != NULL) {
        return -COS_EBUSY;
    }

    while (*path != '\0') {
        char name[COS_NAME_MAX + 1];
        size_t n = 0;
        while (*path != '\0' && *path != '/') {
            if (n == COS_NAME_MAX) {
                return -COS_ENAMETOOLONG;
            }
            name[n++] = *path++;
        }
        name[n] = '\0';
        while (*path == '/') {
            ++path;
        }
        if (at->entry->inode->type != COS_DT_DIR) {
            return -COS_ENOTDIR;
        }
        bool dot = equal_name(name, ".");
        bool dotdot = equal_name(name, "..");
        if (*path == '\0' && leaf != NULL) {
            if (dot || dotdot) {
                return -COS_EINVAL;
            }
            memcpy(leaf, name, n + 1);
            return 0;
        }
        if (dotdot) {
            ascend(at);
        } else if (!dot) {
            at->entry = *child_link(at->entry, name);
            if (at->entry == NULL) {
                return -COS_ENOENT;
            }
            struct mount *over = covering(vfs, *at);
            if (over != NULL) {
                *at = (struct location){over, over->root};
            }
        }
    }
    return *trailing && at->entry->inode->type != COS_DT_DIR ? -COS_ENOTDIR : 0;
}

static int64_t append_entry(struct vfs *vfs, struct location at, const char *name,
                            unsigned int type, struct dentry **out)
{
    struct dentry **link = child_link(at.entry, name);
    if (*link != NULL) {
        return -COS_EEXIST;
    }
    if (vfs->next_cookie == SIZE_MAX) {
        return -COS_ENOSPC;
    }
    int64_t error = new_entry(at.mount->super, name, type, out);
    if (error == 0) {
        (*out)->parent = at.entry;
        (*out)->cookie = ++vfs->next_cookie;
        *link = *out;
    }
    return error;
}

int64_t vfs_mount(struct vfs *vfs, const char *path, const struct fs_ops *ops)
{
    if (vfs == NULL || path == NULL || ops == NULL || (ops->mutable && ops->create_file == NULL)) {
        return -COS_EINVAL;
    }
    struct superblock *super = kmalloc(sizeof(*super));
    struct mount *mount = kmalloc(sizeof(*mount));
    if (super == NULL || mount == NULL) {
        kfree(super);
        kfree(mount);
        return -COS_ENOMEM;
    }
    *super = (struct superblock){.refs = 1, .ops = ops};
    *mount = (struct mount){.refs = 1, .super = super};
    int64_t error = new_entry(super, "", COS_DT_DIR, &mount->root);
    if (error != 0) {
        mount_put(mount);
        return error;
    }

    bool enabled = spin_lock_irqsave(&vfs->lock);
    if (equal_name(path, "/")) {
        if (vfs->root != NULL) {
            error = -COS_EBUSY;
        } else {
            vfs->root = mount;
        }
    } else {
        struct location at;
        bool trailing;
        error = walk(vfs, NULL, path, &at, NULL, &trailing);
        if (error == 0) {
            if (at.entry->inode->type != COS_DT_DIR) {
                error = -COS_ENOTDIR;
            } else if (at.entry == at.mount->root) {
                error = -COS_EBUSY;
            } else {
                mount->parent = at.mount;
                mount->covered = at.entry;
                retain(&at.mount->refs);
                retain(&at.entry->refs);
            }
        }
    }
    if (error == 0) {
        mount->next = vfs->mounts;
        vfs->mounts = mount;
    }
    spin_unlock_irqrestore(&vfs->lock, enabled);
    if (error != 0) {
        mount_put(mount);
    }
    return error;
}

int64_t vfs_unmount(struct vfs *vfs, const char *path)
{
    bool enabled = spin_lock_irqsave(&vfs->lock);
    struct location at;
    bool trailing;
    int64_t error = walk(vfs, NULL, path, &at, NULL, &trailing);
    if (error == 0) {
        if (at.entry != at.mount->root) {
            error = -COS_EINVAL;
        } else if (atomic_load_explicit(&at.mount->refs, memory_order_acquire) != 1) {
            error = -COS_EBUSY;
        } else {
            struct mount **link = &vfs->mounts;
            while (*link != at.mount) {
                link = &(*link)->next;
            }
            *link = at.mount->next;
            if (vfs->root == at.mount) {
                vfs->root = NULL;
            }
        }
    }
    spin_unlock_irqrestore(&vfs->lock, enabled);
    if (error == 0) {
        mount_put(at.mount);
    }
    return error;
}

int64_t vfs_mkdir(struct vfs *vfs, const char *path)
{
    return vfs_mkdir_at(vfs, NULL, path);
}

int64_t vfs_mkdir_at(struct vfs *vfs, const struct file *cwd, const char *path)
{
    char name[COS_NAME_MAX + 1];
    struct location at;
    struct dentry *entry;
    bool trailing;
    bool enabled = spin_lock_irqsave(&vfs->lock);
    int64_t error = walk(vfs, cwd, path, &at, name, &trailing);
    if (error == 0) {
        error = at.mount->super->ops->mutable ? append_entry(vfs, at, name, COS_DT_DIR, &entry)
                                              : -COS_EROFS;
    }
    spin_unlock_irqrestore(&vfs->lock, enabled);
    return error;
}

int64_t vfs_remove(struct vfs *vfs, const char *path, bool directory)
{
    return vfs_remove_at(vfs, NULL, path, directory);
}

int64_t vfs_remove_at(struct vfs *vfs, const struct file *cwd, const char *path, bool directory)
{
    char name[COS_NAME_MAX + 1];
    struct location at;
    bool trailing;
    struct dentry *removed = NULL;
    bool enabled = spin_lock_irqsave(&vfs->lock);
    int64_t error = walk(vfs, cwd, path, &at, name, &trailing);
    if (error == 0) {
        struct dentry **link = child_link(at.entry, name);
        struct dentry *entry = *link;
        if (!at.mount->super->ops->mutable) {
            error = -COS_EROFS;
        } else if (entry == NULL) {
            error = -COS_ENOENT;
        } else if (covering(vfs, (struct location){at.mount, entry}) != NULL) {
            error = -COS_EBUSY;
        } else if ((directory || trailing) && entry->inode->type != COS_DT_DIR) {
            error = -COS_ENOTDIR;
        } else if (!directory && entry->inode->type == COS_DT_DIR) {
            error = -COS_EISDIR;
        } else if (entry->children != NULL) {
            error = -COS_ENOTEMPTY;
        } else {
            *link = entry->next;
            entry->parent = NULL;
            entry->next = NULL;
            removed = entry;
        }
    }
    spin_unlock_irqrestore(&vfs->lock, enabled);
    if (removed != NULL) {
        dentry_put(removed);
    }
    return error;
}

int64_t vfs_add_device(struct vfs *vfs, const char *path, const struct fs_ops *backend,
                       const struct file_ops *ops, void *context)
{
    char name[COS_NAME_MAX + 1];
    struct location at;
    bool trailing;
    bool enabled = spin_lock_irqsave(&vfs->lock);
    int64_t error = walk(vfs, NULL, path, &at, name, &trailing);
    if (error == 0) {
        if (at.mount->super->ops != backend || ops == NULL || trailing) {
            error = -COS_EINVAL;
        } else {
            struct dentry *entry;
            error = append_entry(vfs, at, name, COS_DT_DEVICE, &entry);
            if (error == 0) {
                entry->inode->ops = ops;
                entry->inode->object = context;
            }
        }
    }
    spin_unlock_irqrestore(&vfs->lock, enabled);
    return error;
}

struct file *file_alloc(const struct file_ops *ops, void *object, unsigned int flags)
{
    struct file *file = kmalloc(sizeof(*file));
    if (file != NULL) {
        *file = (struct file){.refs = 1, .ops = ops, .object = object, .flags = flags};
    }
    return file;
}

static int64_t find_open(struct vfs *vfs, const struct file *cwd, const char *path, unsigned int flags,
                         struct location *at, bool *created)
{
    bool trailing;
    int64_t error = walk(vfs, cwd, path, at, NULL, &trailing);
    if (error == 0) {
        if ((flags & (COS_O_CREAT | COS_O_EXCL)) == (COS_O_CREAT | COS_O_EXCL)) {
            return -COS_EEXIST;
        }
        return 0;
    }
    if (error != -COS_ENOENT || (flags & COS_O_CREAT) == 0) {
        return error;
    }
    char name[COS_NAME_MAX + 1];
    error = walk(vfs, cwd, path, at, name, &trailing);
    if (error != 0) {
        return error;
    }
    if (trailing || (flags & COS_O_DIRECTORY) != 0) {
        return -COS_ENOENT;
    }
    if (!at->mount->super->ops->mutable) {
        return -COS_EROFS;
    }
    error = append_entry(vfs, *at, name, COS_DT_FILE, &at->entry);
    *created = error == 0;
    return error;
}

int64_t vfs_open(struct vfs *vfs, const char *path, unsigned int flags, struct file **out)
{
    return vfs_open_at(vfs, NULL, path, flags, out);
}

int64_t vfs_open_at(struct vfs *vfs, const struct file *cwd, const char *path,
                    unsigned int flags, struct file **out)
{
    unsigned int access = flags & COS_O_ACCMODE;
    if ((flags & ~(COS_O_ACCMODE | COS_O_CREAT | COS_O_EXCL | COS_O_TRUNC | COS_O_APPEND |
                   COS_O_DIRECTORY)) != 0 || access == COS_O_ACCMODE ||
        (access == COS_O_RDONLY && (flags & (COS_O_TRUNC | COS_O_APPEND)) != 0)) {
        return -COS_EINVAL;
    }
    struct file *file = file_alloc(NULL, NULL, flags);
    if (file == NULL) {
        return -COS_ENOMEM;
    }
    bool enabled = spin_lock_irqsave(&vfs->lock);
    struct location at;
    bool created = false;
    int64_t error = find_open(vfs, cwd, path, flags, &at, &created);
    if (error == 0) {
        struct inode *inode = at.entry->inode;
        if (inode->type == COS_DT_DIR && access != COS_O_RDONLY) {
            error = -COS_EISDIR;
        } else if (inode->type != COS_DT_DIR && (flags & COS_O_DIRECTORY) != 0) {
            error = -COS_ENOTDIR;
        } else if (!created && (flags & COS_O_TRUNC) != 0) {
            error = inode->ops != NULL && inode->ops->truncate != NULL
                        ? inode->ops->truncate(inode->object) : -COS_EINVAL;
        }
        if (error == 0) {
            retain(&at.entry->refs);
            retain(&at.mount->refs);
            file->ops = inode->ops;
            file->object = inode->object;
            file->vfs = vfs;
            file->mount = at.mount;
            file->dentry = at.entry;
            *out = file;
        }
    }
    spin_unlock_irqrestore(&vfs->lock, enabled);
    if (error != 0) {
        kfree(file);
    }
    return error;
}

int64_t vfs_cwd_path(struct vfs *vfs, const struct file *cwd, char out[COS_PATH_MAX])
{
    bool enabled = spin_lock_irqsave(&vfs->lock);
    size_t at = COS_PATH_MAX - 1;
    out[at] = 0;
    int64_t error = 0;
    if (cwd != NULL) {
        const struct mount *mount = cwd->mount;
        const struct dentry *entry = cwd->dentry;
        while (entry != vfs->root->root) {
            if (entry == mount->root && mount->parent != NULL) {
                entry = mount->covered;
                mount = mount->parent;
            }
            if (entry->parent == NULL) {
                error = -COS_ENOENT;
                break;
            }
            size_t length = 0;
            while (entry->name[length] != 0) {
                ++length;
            }
            if (length >= at) {
                error = -COS_ENAMETOOLONG;
                break;
            }
            at -= length;
            memcpy(out + at, entry->name, length);
            out[--at] = '/';
            entry = entry->parent;
        }
    }
    if (error == 0) {
        if (at == COS_PATH_MAX - 1) {
            out[--at] = '/';
        }
        memmove(out, out + at, COS_PATH_MAX - at);
    }
    spin_unlock_irqrestore(&vfs->lock, enabled);
    return error;
}

void vfs_file_get(struct file *file)
{
    if (file != NULL) {
        retain(&file->refs);
    }
}

bool vfs_regular(const struct file *file)
{
    return file != NULL && file->dentry != NULL && file->dentry->inode->type == COS_DT_FILE;
}

void vfs_file_put(struct file *file)
{
    if (file != NULL && last(&file->refs)) {
        if (file->dentry != NULL) {
            dentry_put(file->dentry);
            mount_put(file->mount);
        } else if (file->ops != NULL && file->ops->release != NULL) {
            file->ops->release(file->object);
        }
        kfree(file);
    }
}

int64_t vfs_read(struct file *file, void *buffer, size_t length)
{
    if ((file->flags & COS_O_ACCMODE) == COS_O_WRONLY) {
        return -COS_EBADF;
    }
    if (file->ops == NULL || file->ops->read == NULL) {
        return file->dentry != NULL && file->dentry->inode->type == COS_DT_DIR
                   ? -COS_EISDIR : -COS_EBADF;
    }
    if (length == 0) {
        return 0;
    }
    bool enabled = spin_lock_irqsave(&file->lock);
    int64_t result = file->ops->read(file->object, &file->offset, buffer, length);
    spin_unlock_irqrestore(&file->lock, enabled);
    return result;
}

int64_t vfs_pread(struct file *file, void *buffer, size_t length, size_t offset)
{
    if (!vfs_regular(file) || file->ops == NULL || file->ops->read == NULL ||
        (file->flags & COS_O_ACCMODE) == COS_O_WRONLY) {
        return -COS_EBADF;
    }
    return file->ops->read(file->object, &offset, buffer, length);
}

int64_t vfs_write(struct file *file, const void *buffer, size_t length)
{
    if ((file->flags & COS_O_ACCMODE) == COS_O_RDONLY) {
        return -COS_EBADF;
    }
    if (file->ops == NULL || file->ops->write == NULL) {
        return -COS_EBADF;
    }
    if (length == 0) {
        return 0;
    }
    bool enabled = spin_lock_irqsave(&file->lock);
    int64_t result = file->ops->write(file->object, &file->offset, buffer, length, file->flags);
    spin_unlock_irqrestore(&file->lock, enabled);
    return result;
}

int64_t vfs_readdir(struct file *file, struct cos_dirent *record)
{
    if (file->dentry == NULL || file->dentry->inode->type != COS_DT_DIR) {
        return -COS_ENOTDIR;
    }
    bool enabled = spin_lock_irqsave(&file->lock);
    spin_lock(&file->vfs->lock);
    const struct dentry *entry = file->dentry->children;
    while (entry != NULL && entry->cookie <= file->offset) {
        entry = entry->next;
    }
    bool found = entry != NULL;
    if (found) {
        *record = (struct cos_dirent){.type = entry->inode->type};
        memcpy(record->name, entry->name, sizeof(record->name));
        file->offset = entry->cookie;
    }
    spin_unlock(&file->vfs->lock);
    spin_unlock_irqrestore(&file->lock, enabled);
    return found;
}

uint16_t vfs_poll(struct file *file, uint16_t events)
{
    unsigned int access = file->flags & COS_O_ACCMODE;
    if (access == COS_O_WRONLY) {
        events &= ~COS_POLLIN;
    } else if (access == COS_O_RDONLY) {
        events &= ~COS_POLLOUT;
    }
    uint16_t ready = COS_POLLIN | COS_POLLOUT;
    if (file->ops != NULL && file->ops->poll != NULL) {
        ready = file->ops->poll(file->object);
    }
    return ready & (events | COS_POLLERR | COS_POLLHUP);
}

static bool fd_reserve(struct fd_table *table, int *fds, size_t count)
{
    bool enabled = spin_lock_irqsave(&table->lock);
    uint32_t bits = 0;
    size_t found = 0;
    for (unsigned int i = 0; i < COS_FD_MAX && found < count; ++i) {
        uint32_t bit = UINT32_C(1) << i;
        if (table->slots[i] == NULL && (table->reserved & bit) == 0) {
            fds[found++] = (int)i;
            bits |= bit;
        }
    }
    if (found == count) {
        table->reserved |= bits;
    }
    spin_unlock_irqrestore(&table->lock, enabled);
    return found == count;
}

static void fd_publish(struct fd_table *table, unsigned int fd, struct file *file)
{
    bool enabled = spin_lock_irqsave(&table->lock);
    table->slots[fd] = file;
    table->reserved &= ~(UINT32_C(1) << fd);
    spin_unlock_irqrestore(&table->lock, enabled);
}

int64_t fd_open(struct fd_table *table, struct vfs *vfs, const char *path, unsigned int flags)
{
    return fd_open_at(table, vfs, NULL, path, flags);
}

int64_t fd_open_at(struct fd_table *table, struct vfs *vfs, const struct file *cwd,
                   const char *path, unsigned int flags)
{
    int fd;
    if (!fd_reserve(table, &fd, 1)) {
        return -COS_EMFILE;
    }
    struct file *file = NULL;
    int64_t error = vfs_open_at(vfs, cwd, path, flags, &file);
    fd_publish(table, (unsigned int)fd, file);
    return error == 0 ? fd : error;
}

void fd_clone(struct fd_table *empty, struct fd_table *source)
{
    bool enabled = spin_lock_irqsave(&source->lock);
    for (size_t i = 0; i < COS_FD_MAX; ++i) {
        empty->slots[i] = source->slots[i];
        vfs_file_get(empty->slots[i]);
    }
    spin_unlock_irqrestore(&source->lock, enabled);
}

struct file *fd_get(struct fd_table *table, uint64_t fd)
{
    if (fd >= COS_FD_MAX) {
        return NULL;
    }
    bool enabled = spin_lock_irqsave(&table->lock);
    struct file *file = table->slots[fd];
    if (file != NULL) {
        retain(&file->refs);
    }
    spin_unlock_irqrestore(&table->lock, enabled);
    return file;
}

int64_t fd_close(struct fd_table *table, uint64_t fd)
{
    if (fd >= COS_FD_MAX) {
        return -COS_EBADF;
    }
    bool enabled = spin_lock_irqsave(&table->lock);
    struct file *file = table->slots[fd];
    table->slots[fd] = NULL;
    spin_unlock_irqrestore(&table->lock, enabled);
    if (file == NULL) {
        return -COS_EBADF;
    }
    vfs_file_put(file);
    return 0;
}

void fd_close_all(struct fd_table *table)
{
    for (unsigned int i = 0; i < COS_FD_MAX; ++i) {
        fd_close(table, i);
    }
}

int64_t fd_pipe(struct fd_table *table, int32_t ends[2])
{
    int fds[2];
    if (!fd_reserve(table, fds, 2)) {
        return -COS_EMFILE;
    }
    int read_fd = fds[0];
    int write_fd = fds[1];
    struct file *files[2] = {NULL, NULL};
    bool made = pipe_create(files);
    bool enabled = spin_lock_irqsave(&table->lock);
    table->slots[read_fd] = files[0];
    table->slots[write_fd] = files[1];
    table->reserved &= ~((UINT32_C(1) << read_fd) | (UINT32_C(1) << write_fd));
    spin_unlock_irqrestore(&table->lock, enabled);
    if (!made) {
        return -COS_ENOMEM;
    }
    ends[0] = read_fd;
    ends[1] = write_fd;
    return 0;
}
