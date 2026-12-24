#ifndef COS_RISCV64_SBI_H
#define COS_RISCV64_SBI_H

#include <stdbool.h>
#include <stdint.h>

/* S-mode only. Returns false on an SBI error. version must be writable. */
bool riscv_sbi_spec_version(uint32_t *version);

/* SBI TIME uses absolute RV64 time-counter ticks. */
bool riscv_sbi_timer_available(void);
bool riscv_sbi_timer_set(uint64_t deadline);
bool riscv_sbi_smp_available(void);
bool riscv_sbi_hart_start(uintptr_t hart, uintptr_t entry, uintptr_t opaque);
bool riscv_sbi_send_ipi(uintptr_t hart);
bool riscv_sbi_remote_sfence(uintptr_t hart);

/* A successful shutdown does not return. On return, the value is an SBI error. */
long riscv_sbi_shutdown(void);

#endif
