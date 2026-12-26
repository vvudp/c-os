#include "process_internal.h"

#include <cos/cpu.h>
#include <cos/heap.h>
#include <cos/irq.h>
#include <cos/memory.h>
#include <cos/sched.h>
#include <uapi/cos/process.h>
#include <uapi/cos/syscall.h>

#define PROCESS_CHILD_MAX 32U

struct child_record {
    struct child_record *next;
    struct user_process *parent;
    struct user_process *child;
    uint32_t pid;
    uint32_t status;
};

static _Atomic uint32_t next_id = 1;

static bool run_user(struct user_thread *thread);

static uint32_t allocate_id(void)
{
    uint32_t current = atomic_load_explicit(&next_id, memory_order_relaxed);
    while (current <= INT32_MAX) {
        if (atomic_compare_exchange_weak_explicit(&next_id, &current, current + 1,
                                                  memory_order_relaxed, memory_order_relaxed)) {
            return current;
        }
    }
    return 0;
}

static struct user_process *allocate_process(const struct process_memory_ops *memory, void *context)
{
    struct user_process *process = kmalloc(sizeof(*process));
    if (process != NULL) {
        *process = (struct user_process){.memory = *memory, .memory_context = context,
                                         .home = cpu_index()};
        process->result.pid = allocate_id();
        process->leader.process = process;
        process->leader.tid = process->result.pid;
        if (process->result.pid == 0) {
            kfree(process);
            return NULL;
        }
    }
    return process;
}

struct file *process_cwd_get(struct user_process *process)
{
    bool enabled = irq_local_save();
    struct file *cwd = process->cwd;
    vfs_file_get(cwd);
    irq_local_restore(enabled);
    return cwd;
}

static void release_process(struct user_process *process)
{
    fd_close_all(&process->files);
    vfs_file_put(process->cwd);
    process_destroy_image(process->image);
    kfree(process);
}

/* Callers only sleep with their kernel root installed and IRQs enabled. */
static void reschedule(void)
{
    if (!thread_wait_tick()) {
        thread_yield();
        if (!sched_local_ready()) {
            cpu_wait_interrupt();
        }
    }
}

static void stop_group(struct user_process *process, uint8_t status, uint8_t signal,
                       bool faulted, uint64_t cause)
{
    bool enabled = irq_local_save();
    if (!process->exiting) {
        process->exiting = true;
        process->result.status = status;
        process->result.faulted = faulted;
        process->result.fault_cause = cause;
        process->term_signal = signal;
    }
    irq_local_restore(enabled);
}

static void finish_group(struct user_process *process)
{
    bool enabled = irq_local_save();
    while (process->running_threads != 0) {
        irq_local_restore(true);
        reschedule();
        irq_local_save();
    }

    while (process->threads != NULL) {
        struct user_thread *thread = process->threads;
        process->threads = thread->next;
        kfree(thread);
    }
    while (process->children != NULL) {
        struct child_record *entry = process->children;
        process->children = entry->next;
        entry->parent = NULL;
        if (entry->child == NULL) {
            kfree(entry);
        }
    }
    irq_local_restore(enabled);
}

static bool run_group(struct user_process *process)
{
    bool ran = run_user(&process->leader);
    stop_group(process, ran ? 0 : 1, 0, false, 0);
    finish_group(process);
    return ran;
}

static void run_child(void *context)
{
    struct user_process *process = context;
    run_group(process);
    struct child_record *record = process->parent_record;
    uint32_t status = (uint32_t)process->result.status << 8 | process->term_signal;
    /* Publish completion and leave the kernel stack before the parent runs. */
    irq_local_save();
    release_process(process);
    record->status = status;
    record->child = NULL;
    if (record->parent == NULL) {
        kfree(record);
    }
    thread_exit();
}

bool process_run(const void *elf, size_t size, const char *name,
                 const struct process_memory_ops *memory, void *memory_context,
                 struct process_result *result)
{
    if (name == NULL || memory == NULL || memory->build_space == NULL || memory->map_ram == NULL ||
        result == NULL) {
        return false;
    }
    size_t length = 0;
    while (length < 64 && name[length] != 0) {
        ++length;
    }
    if (length == 64) {
        return false;
    }

    struct user_process *process = allocate_process(memory, memory_context);
    struct process_args *args = kmalloc(sizeof(*args));
    if (process == NULL || args == NULL) {
        kfree(process);
        kfree(args);
        return false;
    }
    args->argc = 1;
    args->envc = 0;
    args->argv[0] = 0;
    args->used = length + 1;
    memcpy(args->bytes, name, args->used);
    int64_t error;
    process->image = process_load_image(process, elf, size, args, &process->leader.context, &error);
    kfree(args);

    struct vfs *vfs = vfs_system();
    bool ready = process->image != NULL &&
                 fd_open(&process->files, vfs, "/dev/console", COS_O_RDONLY) == 0 &&
                 fd_open(&process->files, vfs, "/dev/console", COS_O_WRONLY) == 1 &&
                 fd_open(&process->files, vfs, "/dev/console", COS_O_WRONLY) == 2;
    bool ran = ready && run_group(process);
    if (ran) {
        *result = process->result;
    }
    release_process(process);
    return ran;
}

static int64_t fork_process(struct user_thread *thread)
{
    struct user_process *parent = thread->process;
    if (parent->running_threads != 0 || thread != &parent->leader) {
        return -COS_EBUSY;
    }
    unsigned int count = 0;
    for (const struct child_record *record = parent->children; record != NULL; record = record->next) {
        ++count;
    }
    if (count == PROCESS_CHILD_MAX) {
        return -COS_EAGAIN;
    }

    struct user_process *child = allocate_process(&parent->memory, parent->memory_context);
    struct child_record *record = kmalloc(sizeof(*record));
    if (child == NULL || record == NULL) {
        kfree(child);
        kfree(record);
        return -COS_ENOMEM;
    }
    child->image = process_clone_image(parent);
    if (child->image == NULL) {
        kfree(child);
        kfree(record);
        return -COS_ENOMEM;
    }
    child->cwd = process_cwd_get(parent);
    fd_clone(&child->files, &parent->files);
    memcpy(child->signals, parent->signals, sizeof(child->signals));
    child->leader.context = thread->context;
    arch_user_set_result(&child->leader.context, 0);
    child->leader.in_signal = thread->in_signal;
    child->leader.signal_context = thread->signal_context;
    uint32_t pid = child->result.pid;

    bool enabled = irq_local_save();
    *record = (struct child_record){parent->children, parent, child, pid, 0};
    child->parent_record = record;
    parent->children = record;
    bool started = thread_create_on(parent->home, run_child, child);
    if (!started) {
        parent->children = record->next;
    }
    irq_local_restore(enabled);
    if (!started) {
        release_process(child);
        kfree(record);
        return -COS_EAGAIN;
    }
    return pid;
}

static int64_t wait_child(struct user_thread *thread, const uint64_t args[6])
{
    uint64_t pid = args[0];
    if ((pid == 0 || (pid > INT32_MAX && pid != UINT64_MAX)) || args[2] > COS_WNOHANG) {
        return -COS_EINVAL;
    }
    struct user_process *process = thread->process;
    if (args[1] != 0 && !process_buffer(process, args[1], NULL, sizeof(uint32_t), VALIDATE_OUTPUT)) {
        return -COS_EFAULT;
    }
    for (;;) {
        bool enabled = irq_local_save();
        bool found = false;
        struct child_record **link = &process->children;
        while (*link != NULL) {
            struct child_record *record = *link;
            if (pid == UINT64_MAX || record->pid == pid) {
                found = true;
                if (record->child == NULL) {
                    if (args[1] != 0 && !process_buffer(process, args[1], &record->status,
                                                         sizeof(record->status), COPY_OUT)) {
                        irq_local_restore(enabled);
                        return -COS_EFAULT;
                    }
                    uint32_t reaped = record->pid;
                    *link = record->next;
                    kfree(record);
                    irq_local_restore(enabled);
                    return reaped;
                }
            }
            link = &record->next;
        }
        irq_local_restore(enabled);
        if (!found) {
            return -COS_ECHILD;
        }
        if (args[2] == COS_WNOHANG) {
            return 0;
        }
        if (process_interrupted(thread)) {
            return -COS_EINTR;
        }
        reschedule();
    }
}

static int64_t copy_vector(struct user_process *process, uint64_t vector, struct process_args *args,
                           uint16_t offsets[PROCESS_ARG_MAX], size_t *count)
{
    if (vector == 0) {
        return 0;
    }
    for (size_t i = 0; i <= PROCESS_ARG_MAX; ++i) {
        user_word_t address;
        if (vector > UINT64_MAX - i * sizeof(address) ||
            !process_buffer(process, vector + i * sizeof(address), &address, sizeof(address),
                            COPY_IN)) {
            return -COS_EFAULT;
        }
        if (address == 0) {
            return 0;
        }
        if (i == PROCESS_ARG_MAX || args->used == sizeof(args->bytes)) {
            return -COS_E2BIG;
        }
        size_t size;
        int64_t error = process_string(process, address, args->bytes + args->used,
                                        sizeof(args->bytes) - args->used, &size);
        if (error != 0) {
            return error == -COS_ENAMETOOLONG ? -COS_E2BIG : error;
        }
        offsets[(*count)++] = (uint16_t)args->used;
        args->used += size;
    }
    return -COS_E2BIG;
}

/* The caller owns the returned buffer. Retry a full small read from offset
 * zero so a concurrent writer cannot splice two versions into one ELF. */
static int64_t read_executable(struct file *file, void **bytes)
{
    size_t capacity = 64U * 1024U;
    for (;;) {
        *bytes = kmalloc(capacity);
        if (*bytes == NULL) {
            return -COS_ENOMEM;
        }
        int64_t size = vfs_pread(file, *bytes, capacity, 0);
        if (size != (int64_t)capacity || capacity >= VFS_FILE_MAX) {
            return size;
        }
        kfree(*bytes);
        capacity = VFS_FILE_MAX;
    }
}

static int64_t exec_process(struct user_thread *thread, const uint64_t operands[6])
{
    struct user_process *process = thread->process;
    if (process->running_threads != 0 || thread != &process->leader) {
        return -COS_EBUSY;
    }
    char path[COS_PATH_MAX];
    size_t size;
    int64_t error = process_string(process, operands[0], path, sizeof(path), &size);
    if (error != 0) {
        return error;
    }

    struct process_args *args = kmalloc(sizeof(*args));
    if (args == NULL) {
        return -COS_ENOMEM;
    }
    args->argc = 0;
    args->envc = 0;
    args->used = 0;
    error = copy_vector(process, operands[1], args, args->argv, &args->argc);
    if (error == 0) {
        error = copy_vector(process, operands[2], args, args->envp, &args->envc);
    }
    struct file *executable = NULL;
    if (error == 0) {
        struct file *cwd = process_cwd_get(process);
        error = vfs_open_at(vfs_system(), cwd, path, COS_O_RDONLY, &executable);
        vfs_file_put(cwd);
        if (error == 0 && !vfs_regular(executable)) {
            error = -COS_ENOEXEC;
        }
    }

    void *bytes = NULL;
    if (error == 0) {
        error = read_executable(executable, &bytes);
    }
    vfs_file_put(executable);
    struct user_context initial;
    struct process_image *image = NULL;
    if (error >= 0) {
        image = process_load_image(process, bytes, (size_t)error, args, &initial, &error);
    }
    kfree(bytes);
    kfree(args);
    if (image == NULL) {
        return error;
    }

    struct process_image *old = process->image;
    process->image = image;
    process_destroy_image(old);
    thread->context = initial;
    thread->in_signal = false;
    for (size_t i = 0; i < sizeof(process->signals) / sizeof(process->signals[0]); ++i) {
        if (process->signals[i].handler != COS_SIG_IGN) {
            process->signals[i] = (struct signal_slot){0};
        }
    }
    return 0;
}

static bool supported_signal(uint64_t signal)
{
    return signal == COS_SIGINT || signal == COS_SIGILL || signal == COS_SIGKILL ||
           signal == COS_SIGUSR1 || signal == COS_SIGSEGV || signal == COS_SIGTERM;
}

static int64_t send_signal(struct user_process *process, uint64_t pid, uint64_t signal)
{
    if (signal != 0 && !supported_signal(signal)) {
        return -COS_EINVAL;
    }
    bool enabled = irq_local_save();
    struct user_process *target = pid == process->result.pid ? process : NULL;
    for (struct child_record *child = process->children; target == NULL && child != NULL;
         child = child->next) {
        if (child->pid == pid) {
            target = child->child;
        }
    }
    int64_t result = -COS_ESRCH;
    if (target != NULL && !target->exiting) {
        if (signal != 0 && target->signals[signal].handler != COS_SIG_IGN) {
            target->pending |= UINT32_C(1) << signal;
        }
        result = 0;
    }
    irq_local_restore(enabled);
    return result;
}

static int64_t set_signal(struct user_process *process, const uint64_t args[6])
{
    uint64_t signal = args[0];
    if (!supported_signal(signal) || signal == COS_SIGKILL ||
        (args[1] > COS_SIG_IGN && (!process_executable(process, args[1]) ||
                                  !process_executable(process, args[2])))) {
        return -COS_EINVAL;
    }
    bool enabled = irq_local_save();
    uint64_t previous = process->signals[signal].handler;
    process->signals[signal] = (struct signal_slot){args[1], args[2]};
    if (args[1] == COS_SIG_IGN) {
        process->pending &= ~(UINT32_C(1) << signal);
    }
    irq_local_restore(enabled);
    return (int64_t)previous;
}

static uint32_t deliverable(const struct user_thread *thread)
{
    return thread->in_signal ? thread->process->pending & (UINT32_C(1) << COS_SIGKILL)
                             : thread->process->pending;
}

bool process_interrupted(struct user_thread *thread)
{
    bool enabled = irq_local_save();
    bool interrupted = thread->process->exiting || deliverable(thread) != 0;
    irq_local_restore(enabled);
    return interrupted;
}

static bool prepare_user(struct user_thread *thread)
{
    struct user_process *process = thread->process;
    if (cpu_index() != process->home) {
        __builtin_trap();
    }
    if (process->exiting) {
        return false;
    }
    uint32_t pending = deliverable(thread);
    if (pending == 0) {
        return true;
    }
    unsigned int signal = (pending & (UINT32_C(1) << COS_SIGKILL)) != 0
                             ? COS_SIGKILL : (unsigned int)__builtin_ctz(pending);
    process->pending &= ~(UINT32_C(1) << signal);
    struct signal_slot action = process->signals[signal];
    if (action.handler == COS_SIG_DFL) {
        stop_group(process, 0, (uint8_t)signal, false, 0);
        return false;
    }
    if (action.handler != COS_SIG_IGN) {
        thread->signal_context = thread->context;
        thread->in_signal = true;
        arch_user_signal(&thread->context, action.handler, action.restorer, signal);
    }
    return true;
}

static void run_user_thread(void *context)
{
    struct user_thread *thread = context;
    struct user_process *process = thread->process;
    if (!run_user(thread)) {
        thread->status = 1;
    }
    irq_local_save();
    thread->done = true;
    --process->running_threads;
    thread_exit();
}

static int64_t create_user_thread(struct user_process *process, const uint64_t args[6])
{
    uint64_t stack = args[2];
    uint64_t tls = args[4];
    if (stack % ARCH_USER_STACK_ALIGN != 0 || stack < ARCH_USER_STACK_ALIGN ||
        !process_executable(process, args[0]) || !process_executable(process, args[3]) ||
        !process_buffer(process, stack - ARCH_USER_STACK_ALIGN, NULL, ARCH_USER_STACK_ALIGN,
                        VALIDATE_OUTPUT)) {
        return -COS_EINVAL;
    }
    struct user_thread *thread = kmalloc(sizeof(*thread));
    if (thread == NULL) {
        return -COS_ENOMEM;
    }
    uint32_t tid = allocate_id();
    if (tid == 0) {
        kfree(thread);
        return -COS_EAGAIN;
    }
    if (tls != 0 && (tls % _Alignof(int32_t) != 0 ||
                     !process_buffer(process, tls, NULL, sizeof(int32_t), VALIDATE_OUTPUT))) {
        kfree(thread);
        return -COS_EFAULT;
    }
    *thread = (struct user_thread){.process = process, .tid = tid};
    arch_user_start_thread(&thread->context, args[0], args[1], stack, args[3], tls);

    bool enabled = irq_local_save();
    bool started = !process->exiting && process->thread_objects < PROCESS_THREAD_MAX &&
                   thread_create_on(process->home, run_user_thread, thread);
    if (started) {
        int32_t zero = 0;
        if (tls != 0 && !process_buffer(process, tls, &zero, sizeof(zero), COPY_OUT)) {
            __builtin_trap();
        }
        thread->next = process->threads;
        process->threads = thread;
        ++process->running_threads;
        ++process->thread_objects;
    }
    irq_local_restore(enabled);
    if (!started) {
        kfree(thread);
        return -COS_EAGAIN;
    }
    return tid;
}

static int64_t join_thread(struct user_thread *caller, uint64_t tid, uint64_t output)
{
    struct user_process *process = caller->process;
    if (tid == caller->tid || tid == process->leader.tid) {
        return -COS_EINVAL;
    }
    for (;;) {
        bool enabled = irq_local_save();
        struct user_thread **link = &process->threads;
        while (*link != NULL && (*link)->tid != tid) {
            link = &(*link)->next;
        }
        struct user_thread *thread = *link;
        if (thread == NULL) {
            irq_local_restore(enabled);
            return -COS_ESRCH;
        }
        if (thread->done) {
            uint32_t status = thread->status;
            if (output != 0 && !process_buffer(process, output, &status, sizeof(status), COPY_OUT)) {
                irq_local_restore(enabled);
                return -COS_EFAULT;
            }
            *link = thread->next;
            --process->thread_objects;
            kfree(thread);
            irq_local_restore(enabled);
            return 0;
        }
        irq_local_restore(enabled);
        if (process_interrupted(caller)) {
            return -COS_EINTR;
        }
        reschedule();
    }
}

static enum syscall_action exit_user(struct user_thread *thread, uint64_t status, bool group)
{
    if (status > UINT8_MAX) {
        return syscall_reply(thread, -COS_EINVAL);
    }
    struct user_process *process = thread->process;
    thread->status = (uint8_t)status;
    if (group || thread == &process->leader) {
        stop_group(process, thread->status, 0, false, 0);
    }
    return SYSCALL_EXIT;
}

static enum syscall_action sys_exit(struct user_thread *thread, const uint64_t args[6])
{
    return exit_user(thread, args[0], true);
}

static enum syscall_action sys_thread_exit(struct user_thread *thread, const uint64_t args[6])
{
    return exit_user(thread, args[0], false);
}

static enum syscall_action sys_getpid(struct user_thread *thread, const uint64_t args[6])
{
    (void)args;
    return syscall_reply(thread, thread->process->result.pid);
}

static enum syscall_action sys_gettid(struct user_thread *thread, const uint64_t args[6])
{
    (void)args;
    return syscall_reply(thread, thread->tid);
}

static enum syscall_action sys_fork(struct user_thread *thread, const uint64_t args[6])
{
    (void)args;
    return syscall_reply(thread, fork_process(thread));
}

static enum syscall_action sys_waitpid(struct user_thread *thread, const uint64_t args[6])
{
    return syscall_reply(thread, wait_child(thread, args));
}

static enum syscall_action sys_mmap(struct user_thread *thread, const uint64_t args[6])
{
    return syscall_reply(thread, process_mmap(thread->process, args));
}

static enum syscall_action sys_munmap(struct user_thread *thread, const uint64_t args[6])
{
    return syscall_reply(thread, process_munmap(thread->process, args[0], args[1]));
}

static enum syscall_action sys_kill(struct user_thread *thread, const uint64_t args[6])
{
    return syscall_reply(thread, send_signal(thread->process, args[0], args[1]));
}

static enum syscall_action sys_sigaction(struct user_thread *thread, const uint64_t args[6])
{
    return syscall_reply(thread, set_signal(thread->process, args));
}

static enum syscall_action sys_thread_create(struct user_thread *thread, const uint64_t args[6])
{
    return syscall_reply(thread, create_user_thread(thread->process, args));
}

static enum syscall_action sys_thread_join(struct user_thread *thread, const uint64_t args[6])
{
    return syscall_reply(thread, join_thread(thread, args[0], args[1]));
}

static enum syscall_action sys_yield(struct user_thread *thread, const uint64_t args[6])
{
    (void)args;
    arch_user_set_result(&thread->context, 0);
    return SYSCALL_YIELD;
}

static enum syscall_action sys_execve(struct user_thread *thread, const uint64_t args[6])
{
    int64_t result = exec_process(thread, args);
    return result == 0 ? SYSCALL_RETURN : syscall_reply(thread, result);
}

static enum syscall_action sys_sigreturn(struct user_thread *thread, const uint64_t args[6])
{
    (void)args;
    if (!thread->in_signal) {
        return syscall_reply(thread, -COS_EINVAL);
    }
    thread->in_signal = false;
    thread->context = thread->signal_context;
    return SYSCALL_RETURN;
}

static const syscall_handler syscall_table[] = {
    [COS_SYS_WRITE] = sys_write,
    [COS_SYS_EXIT] = sys_exit,
    [COS_SYS_GETPID] = sys_getpid,
    [COS_SYS_YIELD] = sys_yield,
    [COS_SYS_OPEN] = sys_open,
    [COS_SYS_READ] = sys_read,
    [COS_SYS_CLOSE] = sys_close,
    [COS_SYS_MKDIR] = sys_mkdir,
    [COS_SYS_UNLINK] = sys_unlink,
    [COS_SYS_RMDIR] = sys_rmdir,
    [COS_SYS_READDIR] = sys_readdir,
    [COS_SYS_PIPE] = sys_pipe,
    [COS_SYS_POLL] = sys_poll,
    [COS_SYS_FORK] = sys_fork,
    [COS_SYS_EXECVE] = sys_execve,
    [COS_SYS_WAITPID] = sys_waitpid,
    [COS_SYS_MMAP] = sys_mmap,
    [COS_SYS_MUNMAP] = sys_munmap,
    [COS_SYS_KILL] = sys_kill,
    [COS_SYS_SIGACTION] = sys_sigaction,
    [COS_SYS_SIGRETURN] = sys_sigreturn,
    [COS_SYS_THREAD_CREATE] = sys_thread_create,
    [COS_SYS_THREAD_EXIT] = sys_thread_exit,
    [COS_SYS_THREAD_JOIN] = sys_thread_join,
    [COS_SYS_CHDIR] = sys_chdir,
    [COS_SYS_GETCWD] = sys_getcwd,
    [COS_SYS_GETTID] = sys_gettid,
};

static enum syscall_action dispatch_syscall(struct user_thread *thread)
{
    const struct user_context *context = &thread->context;
    uint64_t number = arch_user_syscall_number(context);
    if (number >= sizeof(syscall_table) / sizeof(syscall_table[0]) ||
        syscall_table[number] == NULL) {
        return syscall_reply(thread, -COS_ENOSYS);
    }
    return syscall_table[number](thread, arch_user_syscall_args(context));
}

static bool run_user(struct user_thread *thread)
{
    const struct thread *current = thread_current();
    const struct address_space *kernel = address_space_current();
    if (current == NULL || kernel == NULL || current->task->address_space != kernel) {
        return false;
    }

    struct user_process *process = thread->process;
    bool enabled = irq_local_save();
    while (prepare_user(thread)) {
        /* execve can replace the image. Borrow this root for one entry only. */
        enum user_event event = arch_user_enter(&thread->context, &process->image->space, kernel);
        if (event == USER_ENTRY_FAILED) {
            irq_local_restore(enabled);
            return false;
        }
        if (event == USER_SYSCALL) {
            irq_local_restore(true);
            enum syscall_action action = dispatch_syscall(thread);
            irq_local_save();
            if (action == SYSCALL_RETURN) {
                continue;
            }
            if (action == SYSCALL_EXIT) {
                break;
            }
        } else if (event != USER_PREEMPTED) {
            if (event == USER_STORE_PAGE_FAULT &&
                process_cow(process, arch_user_fault_address(&thread->context))) {
                continue;
            }
            uint8_t signal = event == USER_ILLEGAL_INSTRUCTION ? COS_SIGILL : COS_SIGSEGV;
            stop_group(process, 0, signal, true, arch_user_fault_cause(&thread->context));
            break;
        }

        /* Preemption and an explicit yield both resume at the saved PC. */
        irq_local_restore(enabled);
        thread_yield();
        irq_local_save();
    }
    irq_local_restore(enabled);
    return true;
}
