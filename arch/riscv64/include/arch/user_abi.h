#ifndef COS_RISCV64_USER_ABI_H
#define COS_RISCV64_USER_ABI_H

#include <stdbool.h>
#include <stdint.h>

/* Native LP64 stack slots and pointers in argv/envp. */
typedef uint64_t user_word_t;
#define ARCH_USER_STACK_ALIGN 16U

static inline bool arch_user_pc_aligned(uint64_t pc)
{
    /* The target ISA includes compressed instructions. */
    return (pc & 1) == 0;
}

static inline bool arch_elf_supported(uint16_t machine, uint32_t flags)
{
    enum { EM_RISCV = 243, EF_RISCV_RVC = 1 };
    return machine == EM_RISCV && (flags & ~EF_RISCV_RVC) == 0;
}

static inline bool arch_elf_ignored_segment(uint32_t type)
{
    enum { PT_RISCV_ATTRIBUTES = 0x70000003 };
    return type == PT_RISCV_ATTRIBUTES;
}

#endif
