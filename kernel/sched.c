#include <cos/sched.h>

#include <cos/arch_context.h>
#include <cos/heap.h>
#include <cos/cpu.h>
#include <cos/irq.h>
#include <cos/timer.h>
#include <cos/spinlock.h>

#define KERNEL_STACK_ORDER 2U
#define KERNEL_STACK_SIZE ((size_t)PAGE_SIZE << KERNEL_STACK_ORDER)
#define TICK_WAIT_WAKE_MAX 16U

static struct task kernel_task;
static struct thread idle_threads[COS_MAX_CPUS];
static struct cpu cpus[COS_MAX_CPUS];
static struct spinlock scheduler_lock;
static boot_map_fn map_thread_stack;
static unsigned int next_cpu;
static struct cpu *local_cpu(void)
{
    return &cpus[cpu_index()];
}

bool sched_lock(void)
{
    return spin_lock_irqsave(&scheduler_lock);
}

void sched_unlock(bool enabled)
{
    spin_unlock_irqrestore(&scheduler_lock, enabled);
}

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
    struct thread *thread = local_cpu()->exited;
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
    local_cpu()->exited = NULL;

    if (!page_free_order(thread->stack_pa, KERNEL_STACK_ORDER) || !kfree(thread)) {
        __builtin_trap();
    }
}

/* The incoming context inherits the lock once the outgoing stack is inactive. */
static void dispatch(void)
{
    if (address_space_current() != kernel_task.address_space) {
        __builtin_trap();
    }
    struct cpu *cpu = local_cpu();
    struct thread *previous = cpu->current;
    struct thread *next = dequeue(&cpu->runqueue);
    if (next == NULL) {
        next = cpu->idle;
    }
    next->state = THREAD_RUNNING;
    cpu->current = next;
    arch_context_switch(&previous->context, next->context);
    reap_exited();
}

static _Noreturn void thread_start(void)
{
    reap_exited();
    struct thread *thread = local_cpu()->current;
    sched_unlock(true);
    thread->entry(thread->argument);
    thread_exit();
}

bool sched_attach_cpu(uintptr_t hart_id)
{
    unsigned int index = cpu_index();
    bool enabled = sched_lock();
    struct cpu *cpu = &cpus[index];
    bool attached = cpu->current == NULL && kernel_task.address_space != NULL &&
                    kernel_task.address_space == address_space_current();
    if (attached) {
        struct thread *idle = &idle_threads[index];
        *idle = (struct thread){.task = &kernel_task, .task_next = kernel_task.threads,
                                .state = THREAD_RUNNING, .cpu_index = index};
        kernel_task.threads = idle;
        ++kernel_task.thread_count;
        *cpu = (struct cpu){.hart_id = hart_id, .current = idle, .idle = idle};
    }
    sched_unlock(enabled);
    return attached;
}

bool sched_init(uintptr_t hart_id, const struct address_space *space, boot_map_fn map_stack)
{
    if (kernel_task.address_space != NULL || space == NULL || space != address_space_current() ||
        map_stack == NULL) {
        return false;
    }

    kernel_task.address_space = space;
    map_thread_stack = map_stack;
    return sched_attach_cpu(hart_id);
}

void sched_request_preempt(void)
{
    local_cpu()->preempt_requested = true;
}

static void scheduler_tick(void)
{
    struct cpu *cpu = local_cpu();
    bool enabled = sched_lock();
    ++cpu->ticks;
    for (unsigned int i = 0; i < TICK_WAIT_WAKE_MAX; ++i) {
        if (wait_queue_wake_first_locked(&cpu->tick_waiters) == NULL) {
            break;
        }
    }
    sched_unlock(enabled);
    sched_request_preempt();
}

bool sched_start_preemption(uint64_t interval)
{
    return local_cpu()->current != NULL && timer_start_tick(interval, scheduler_tick);
}

bool sched_take_preempt_request(void)
{
    struct cpu *cpu = local_cpu();
    bool requested = cpu->preempt_requested;
    cpu->preempt_requested = false;
    if (!requested || address_space_current() != kernel_task.address_space) {
        return false;
    }
    return sched_local_ready();
}

bool sched_local_ready(void)
{
    bool enabled = sched_lock();
    bool ready = local_cpu()->runqueue.head != NULL;
    sched_unlock(enabled);
    return ready;
}

static void make_runnable(struct thread *thread)
{
    enqueue(&cpus[thread->cpu_index].runqueue, thread);
    if (thread->cpu_index != cpu_index()) {
        cpu_reschedule(thread->cpu_index);
    }
}

bool thread_create(thread_entry_t entry, void *argument)
{
    bool enabled = sched_lock();
    uint64_t online = cpu_online_mask();
    unsigned int cpu = next_cpu;
    if (online != 0) {
        while ((online & (UINT64_C(1) << cpu)) == 0) {
            cpu = (cpu + 1) % COS_MAX_CPUS;
        }
        next_cpu = (cpu + 1) % COS_MAX_CPUS;
    }
    sched_unlock(enabled);
    return thread_create_on(cpu, entry, argument);
}

bool thread_create_on(unsigned int cpu, thread_entry_t entry, void *argument)
{
    if (cpu >= COS_MAX_CPUS || (cpu_online_mask() & (UINT64_C(1) << cpu)) == 0 ||
        local_cpu()->current == NULL || entry == NULL ||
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
        .entry = entry, .argument = argument, .cpu_index = cpu,
    };

    bool enabled = sched_lock();
    thread->task_next = kernel_task.threads;
    kernel_task.threads = thread;
    ++kernel_task.thread_count;
    make_runnable(thread);
    sched_unlock(enabled);
    return true;
}

const struct thread *thread_current(void)
{
    return local_cpu()->current;
}

void thread_yield(void)
{
    bool enabled = sched_lock();
    struct cpu *cpu = local_cpu();
    if (cpu->runqueue.head != NULL) {
        struct thread *current = cpu->current;
        if (current == cpu->idle) {
            current->state = THREAD_IDLE;
        } else {
            enqueue(&cpu->runqueue, current);
        }
        dispatch();
    }
    sched_unlock(enabled);
}

static bool tick_changed(void *context)
{
    const uint64_t *previous = context;
    return local_cpu()->ticks != *previous;
}

bool thread_wait_tick(void)
{
    bool enabled = sched_lock();
    struct cpu *cpu = local_cpu();
    uint64_t previous = cpu->ticks;
    bool waited = wait_queue_wait_locked(&cpu->tick_waiters, tick_changed, &previous);
    sched_unlock(enabled);
    return waited;
}

bool thread_migrate(unsigned int cpu)
{
    if (cpu >= COS_MAX_CPUS || (cpu_online_mask() & (UINT64_C(1) << cpu)) == 0) {
        return false;
    }
    bool enabled = sched_lock();
    struct cpu *local = local_cpu();
    struct thread *current = local->current;
    bool allowed = current != NULL && current != local->idle &&
                   address_space_current() == kernel_task.address_space;
    if (allowed && cpu != cpu_index()) {
        current->cpu_index = cpu;
        make_runnable(current);
        dispatch();
    }
    sched_unlock(enabled);
    return allowed;
}

bool wait_queue_wait_locked(struct wait_queue *queue, wait_condition_t ready, void *context)
{
    struct cpu *cpu = local_cpu();
    struct thread *current = cpu->current;
    if (queue == NULL || ready == NULL || current == NULL || current == cpu->idle ||
        address_space_current() != kernel_task.address_space) {
        return false;
    }

    while (!ready(context)) {
        current->state = THREAD_BLOCKED;
        current->wait_next = NULL;
        if (queue->tail == NULL) {
            queue->head = current;
        } else {
            queue->tail->wait_next = current;
        }
        queue->tail = current;
        dispatch();
    }
    return true;
}

bool wait_queue_wait(struct wait_queue *queue, wait_condition_t ready, void *context)
{
    bool enabled = sched_lock();
    bool waited = wait_queue_wait_locked(queue, ready, context);
    sched_unlock(enabled);
    return waited;
}

const struct thread *wait_queue_wake_first_locked(struct wait_queue *queue)
{
    if (queue == NULL) {
        return NULL;
    }

    struct thread *thread = queue->head;
    if (thread != NULL) {
        queue->head = thread->wait_next;
        if (queue->head == NULL) {
            queue->tail = NULL;
        }
        thread->wait_next = NULL;
        make_runnable(thread);
    }
    return thread;
}

const struct thread *wait_queue_wake_first(struct wait_queue *queue)
{
    bool enabled = sched_lock();
    const struct thread *thread = wait_queue_wake_first_locked(queue);
    sched_unlock(enabled);
    return thread;
}

bool wait_queue_wake_one(struct wait_queue *queue)
{
    bool enabled = sched_lock();
    bool woke = wait_queue_wake_first_locked(queue) != NULL;
    sched_unlock(enabled);
    return woke;
}

_Noreturn void thread_exit_locked(void)
{
    struct cpu *cpu = local_cpu();
    struct thread *current = cpu->current;
    if (current == NULL || current == cpu->idle) {
        __builtin_trap();
    }
    current->state = THREAD_EXITED;
    cpu->exited = current;
    dispatch();
    __builtin_trap();
}

_Noreturn void thread_exit(void)
{
    sched_lock();
    thread_exit_locked();
}
