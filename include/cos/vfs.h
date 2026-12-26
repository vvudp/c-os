#ifndef COS_VFS_H
#define COS_VFS_H

#include <cos/spinlock.h>
#include <uapi/cos/fs.h>

/* Maximal tmpfs file and exec snapshot size. Internal to this image. */
#ifdef COS_DEVELOPMENT
#define VFS_FILE_MAX (2U * 1024U * 1024U)
#else
#define VFS_FILE_MAX (64U * 1024U)
#endif

struct file;
struct mount;
struct inode;

struct vfs {
    struct spinlock lock;
    struct mount *mounts;
    struct mount *root;
    size_t next_cookie;
};

struct file_ops {
    int64_t (*read)(void *object, size_t *offset, void *buffer, size_t length);
    int64_t (*write)(void *object, size_t *offset, const void *buffer, size_t length,
                     unsigned int flags);
    int64_t (*truncate)(void *object);
    uint16_t (*poll)(void *object);
    void (*release)(void *object);
};

struct fs_ops {
    bool mutable;
    /* Initialize an empty regular inode under the namespace lock. */
    int64_t (*create_file)(struct inode *inode);
};

struct fd_table {
    struct spinlock lock;
    struct file *slots[COS_FD_MAX];
    uint32_t reserved;
};

/* Zero-initialize both objects. Mount and file callers own the namespace. */
int64_t vfs_mount(struct vfs *vfs, const char *path, const struct fs_ops *ops);
int64_t vfs_unmount(struct vfs *vfs, const char *path);
int64_t vfs_mkdir(struct vfs *vfs, const char *path);
int64_t vfs_remove(struct vfs *vfs, const char *path, bool directory);
int64_t vfs_open(struct vfs *vfs, const char *path, unsigned int flags, struct file **out);
int64_t vfs_open_at(struct vfs *vfs, const struct file *cwd, const char *path,
                    unsigned int flags, struct file **out);
int64_t vfs_mkdir_at(struct vfs *vfs, const struct file *cwd, const char *path);
int64_t vfs_remove_at(struct vfs *vfs, const struct file *cwd, const char *path, bool directory);
int64_t vfs_cwd_path(struct vfs *vfs, const struct file *cwd, char out[COS_PATH_MAX]);

/* Device context and ops must outlive the mount and any open files. */
int64_t vfs_add_device(struct vfs *vfs, const char *path, const struct fs_ops *backend,
                       const struct file_ops *ops, void *context);

/* A successful open or fd_get returns an owned file reference. */
void vfs_file_put(struct file *file);
void vfs_file_get(struct file *file);
bool vfs_regular(const struct file *file);
int64_t vfs_read(struct file *file, void *buffer, size_t length);
int64_t vfs_pread(struct file *file, void *buffer, size_t length, size_t offset);
int64_t vfs_write(struct file *file, const void *buffer, size_t length);
int64_t vfs_readdir(struct file *file, struct cos_dirent *entry);
uint16_t vfs_poll(struct file *file, uint16_t events);

/* fd_open owns publication and cancels its reservation on error. */
int64_t fd_open(struct fd_table *table, struct vfs *vfs, const char *path, unsigned int flags);
int64_t fd_open_at(struct fd_table *table, struct vfs *vfs, const struct file *cwd,
                   const char *path, unsigned int flags);
void fd_clone(struct fd_table *empty, struct fd_table *source);
struct file *fd_get(struct fd_table *table, uint64_t fd);
int64_t fd_close(struct fd_table *table, uint64_t fd);
void fd_close_all(struct fd_table *table);
int64_t fd_pipe(struct fd_table *table, int32_t ends[2]);

extern const struct fs_ops tmpfs_ops;
extern const struct fs_ops devfs_ops;
struct vfs *vfs_system(void);

#endif
