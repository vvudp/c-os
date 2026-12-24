#ifndef COS_PROCESS_H
#define COS_PROCESS_H

#include <cos/address_space.h>
#include <cos/page.h>

struct user_process;

struct process_memory_ops {
    /* Build a private inactive root with supervisor-only kernel mappings.
     * On failure release any partially built page tables before returning. */
    bool (*build_space)(struct address_space *space, void *context);
    boot_map_fn map_ram;
    uint64_t timer_hz;
};

struct process_result {
    uint32_t pid;
    uint8_t status;
    bool faulted;
    uint64_t fault_cause;
};

/* Run one immutable embedded ELF to exit or fault in normal kernel context.
 * The caller retains the ELF and argv[0] for the call. The platform context
 * must stay valid for all descendant processes, including orphans.
 * On success all private mappings and frames are reclaimed before returning.
 */
bool process_run(const void *elf, size_t size, const char *name,
                 const struct process_memory_ops *memory, void *memory_context,
                 struct process_result *result);

enum syscall_action {
    SYSCALL_RETURN,
    SYSCALL_YIELD,
    SYSCALL_EXIT,
};

#endif
