#include <cos/vfs.h>

/* The kernel registers device nodes through vfs_add_device. */
const struct fs_ops devfs_ops = {0};
