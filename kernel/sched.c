#include <cos/sched.h>

#include <cos/arch_context.h>
#include <cos/heap.h>
#include <cos/irq.h>

#define KERNEL_STACK_ORDER 2U
#define KERNEL_STACK_SIZE ((size_t)PAGE_SIZE << KERNEL_STACK_ORDER)

static struct task kernel_task;
static struct thread boot_thread;
static struct cpu boot_cpu;
static boot_map_fn map_thread_stack;

static void enqueue(struct runqueue *queue, struct thread *thread)
{
    thread->state = THREAD_READY;
    thread->ready_next = NULL;
    if (queue->tail == NULL) {
        queue->head = thread;
    } else {
        queue->tail->ready_next = thread;
    }
    queue->tail = thread;
}

static struct thread *dequeue(struct runqueue *queue)
{
    struct thread *thread = queue->head;
    if (thread != NULL) {
        queue->head = thread->ready_next;
        if (queue->head == NULL) {
            queue->tail = NULL;
        }
        thread->ready_next = NULL;
    }
    return thread;
}

/* The outgoing context is already off its stack and cannot be selected again. */
static void reap_exited(void)
{
    struct thread *thread = boot_cpu.exited;
    if (thread == NULL) {
        return;
    }

    struct task *task = thread->task;
    struct thread **link = &task->threads;
    while (*link != NULL && *link != thread) {
        link = &(*link)->task_next;
    }
    if (*link == NULL) {
        __builtin_trap();
    }
    *link = thread->task_next;
    --task->thread_count;
    boot_cpu.exited = NULL;

    if (!page_free_order(thread->stack_pa, KERNEL_STACK_ORDER) || !kfree(thread)) {
        __builtin_trap();
    }
}

/* The caller has already set the outgoing state. All queue changes mask IRQs. */
static void dispatch(void)
{
    if (address_space_current() != kernel_task.address_space) {
        __builtin_trap();
    }
    struct thread *previous = boot_cpu.current;
    struct thread *next = dequeue(&boot_cpu.runqueue);
    if (next == NULL) {
        next = boot_cpu.idle;
    }
    next->state = THREAD_RUNNING;
    boot_cpu.current = next;
    arch_context_switch(&previous->context, next->context);
    reap_exited();
}

static _Noreturn void thread_start(void)
{
    reap_exited();
    struct thread *thread = boot_cpu.current;
    irq_local_restore(true);
    thread->entry(thread->argument);
    thread_exit();
}

bool sched_init(uintptr_t hart_id, const struct address_space *space, boot_map_fn map_stack)
{
    if (boot_cpu.current != NULL || space == NULL || space != address_space_current() ||
        map_stack == NULL) {
        return false;
    }

    kernel_task = (struct task){.address_space = space, .threads = &boot_thread, .thread_count = 1};
    boot_thread = (struct thread){.task = &kernel_task, .state = THREAD_RUNNING};
    boot_cpu = (struct cpu){.hart_id = hart_id, .current = &boot_thread, .idle = &boot_thread};
    map_thread_stack = map_stack;
    return true;
}

bool thread_create(thread_entry_t entry, void *argument)
{
    if (boot_cpu.current == NULL || entry == NULL ||
        address_space_current() != kernel_task.address_space) {
        return false;
    }

    struct thread *thread = kmalloc(sizeof(*thread));
    if (thread == NULL) {
        return false;
    }

    const struct page *pages = page_alloc_order(KERNEL_STACK_ORDER);
    if (pages == NULL) {
        kfree(thread);
        return false;
    }

    phys_addr_t physical = page_address(pages);
    void *stack = map_thread_stack(physical, KERNEL_STACK_SIZE);
    void *context = arch_context_build(stack, KERNEL_STACK_SIZE, thread_start);
    if (context == NULL) {
        page_free_order(physical, KERNEL_STACK_ORDER);
        kfree(thread);
        return false;
    }

    *thread = (struct thread){
        .task = &kernel_task, .context = context, .stack = stack, .stack_pa = physical,
        .entry = entry, .argument = argument,
    };

    bool enabled = irq_local_save();
    thread->task_next = kernel_task.threads;
    kernel_task.threads = thread;
    ++kernel_task.thread_count;
    enqueue(&boot_cpu.runqueue, thread);
    irq_local_restore(enabled);
    return true;
}

const struct thread *thread_current(void)
{
    return boot_cpu.current;
}

void thread_yield(void)
{
    bool enabled = irq_local_save();
    if (boot_cpu.runqueue.head != NULL) {
        struct thread *current = boot_cpu.current;
        if (current == boot_cpu.idle) {
            current->state = THREAD_IDLE;
        } else {
            enqueue(&boot_cpu.runqueue, current);
        }
        dispatch();
    }
    irq_local_restore(enabled);
}

_Noreturn void thread_exit(void)
{
    irq_local_save();
    struct thread *current = boot_cpu.current;
    if (current == NULL || current == boot_cpu.idle) {
        __builtin_trap();
    }
    current->state = THREAD_EXITED;
    boot_cpu.exited = current;
    dispatch();
    __builtin_trap();
}
