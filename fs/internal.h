#ifndef COS_VFS_INTERNAL_H
#define COS_VFS_INTERNAL_H

#include <cos/vfs.h>

struct superblock {
    atomic_uint refs;
    const struct fs_ops *ops;
};

struct inode {
    atomic_uint refs;
    struct superblock *super;
    unsigned int type;
    const struct file_ops *ops;
    void *object;
};

struct dentry {
    atomic_uint refs;
    struct inode *inode;
    struct dentry *parent;
    struct dentry *children;
    struct dentry *next;
    size_t cookie;
    char name[COS_NAME_MAX + 1];
};

struct mount {
    atomic_uint refs;
    struct superblock *super;
    struct dentry *root;
    struct mount *parent;
    struct dentry *covered;
    struct mount *next;
};

struct file {
    atomic_uint refs;
    struct spinlock lock;
    struct vfs *vfs;
    struct mount *mount;
    struct dentry *dentry;
    const struct file_ops *ops;
    void *object;
    size_t offset;
    unsigned int flags;
};

struct file *file_alloc(const struct file_ops *ops, void *object, unsigned int flags);
bool pipe_create(struct file *ends[2]);

#endif
