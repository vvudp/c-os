#ifndef COS_PROCESS_INTERNAL_H
#define COS_PROCESS_INTERNAL_H

#include <arch/user_abi.h>
#include <cos/arch_user.h>
#include <cos/elf.h>
#include <cos/process.h>
#include <cos/vfs.h>

#define PROCESS_ARG_MAX 16U
#define PROCESS_ARG_BYTES 3072U
#define PROCESS_THREAD_MAX 16U

struct process_args {
    char bytes[PROCESS_ARG_BYTES];
    uint16_t argv[PROCESS_ARG_MAX];
    uint16_t envp[PROCESS_ARG_MAX];
    size_t argc;
    size_t envc;
    size_t used;
};

struct user_frame;

struct user_mapping {
    virt_addr_t address;
    struct user_frame *frame;
    unsigned int permissions;
    bool cow;
    bool mapped;
};

struct process_image {
    struct address_space space;
    size_t count;
    struct user_mapping pages[USER_IMAGE_PAGES];
};

struct child_record;
struct user_process;

struct user_thread {
    struct user_process *process;
    struct user_thread *next;
    struct user_context context;
    struct user_context signal_context;
    uint32_t tid;
    uint8_t status;
    bool done;
    bool in_signal;
};

_Static_assert(_Alignof(struct user_thread) <= _Alignof(max_align_t),
               "kmalloc must satisfy user context alignment");

struct signal_slot {
    uint64_t handler;
    uint64_t restorer;
};

struct user_process {
    struct process_image *image;
    struct process_memory_ops memory;
    void *memory_context;
    struct process_result result;
    struct fd_table files;
    struct file *cwd;
    struct child_record *children;
    struct child_record *parent_record;
    struct user_thread leader;
    struct user_thread *threads;
    struct signal_slot signals[32];
    uint32_t pending;
    unsigned int home;
    unsigned int running_threads;
    unsigned int thread_objects;
    uint8_t term_signal;
    bool exiting;
};

enum copy_direction {
    VALIDATE_OUTPUT,
    COPY_OUT,
    COPY_IN,
};

struct process_image *process_load_image(struct user_process *process, const void *elf,
                                         size_t size, const struct process_args *args,
                                         struct user_context *context, int64_t *error);
void process_destroy_image(struct process_image *image);
struct process_image *process_clone_image(struct user_process *parent);
bool process_cow(struct user_process *process, uint64_t address);
bool process_buffer(struct user_process *process, uint64_t address, void *buffer,
                    size_t size, enum copy_direction direction);
int64_t process_string(struct user_process *process, uint64_t address, char *buffer,
                       size_t capacity, size_t *size);
bool process_executable(struct user_process *process, uint64_t address);
int64_t process_mmap(struct user_process *process, const uint64_t args[6]);
int64_t process_munmap(struct user_process *process, uint64_t address, uint64_t length);

bool process_interrupted(struct user_thread *thread);
struct file *process_cwd_get(struct user_process *process);
/* Handlers borrow the current user thread and its saved argument registers
 * for this call. Return or yield resumes the saved context. A handler that
 * replaces that context must leave its return register intact.
 */
typedef enum syscall_action (*syscall_handler)(struct user_thread *thread,
                                               const uint64_t args[6]);

static inline enum syscall_action syscall_reply(struct user_thread *thread, int64_t value)
{
    arch_user_set_result(&thread->context, value);
    return SYSCALL_RETURN;
}

enum syscall_action sys_write(struct user_thread *thread, const uint64_t args[6]);
enum syscall_action sys_open(struct user_thread *thread, const uint64_t args[6]);
enum syscall_action sys_read(struct user_thread *thread, const uint64_t args[6]);
enum syscall_action sys_close(struct user_thread *thread, const uint64_t args[6]);
enum syscall_action sys_mkdir(struct user_thread *thread, const uint64_t args[6]);
enum syscall_action sys_unlink(struct user_thread *thread, const uint64_t args[6]);
enum syscall_action sys_rmdir(struct user_thread *thread, const uint64_t args[6]);
enum syscall_action sys_readdir(struct user_thread *thread, const uint64_t args[6]);
enum syscall_action sys_pipe(struct user_thread *thread, const uint64_t args[6]);
enum syscall_action sys_poll(struct user_thread *thread, const uint64_t args[6]);
enum syscall_action sys_chdir(struct user_thread *thread, const uint64_t args[6]);
enum syscall_action sys_getcwd(struct user_thread *thread, const uint64_t args[6]);

#endif
