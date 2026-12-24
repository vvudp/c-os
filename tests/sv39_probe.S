    .text
    .balign 4
    .globl sv39_probe_load
    .globl sv39_probe_load_pc
    .globl sv39_probe_load_resume
    .type sv39_probe_load, @function
sv39_probe_load:
sv39_probe_load_pc:
    ld a0, 0(a0)
sv39_probe_load_resume:
    ret
    .size sv39_probe_load, . - sv39_probe_load

    .globl sv39_probe_store
    .globl sv39_probe_store_pc
    .globl sv39_probe_store_resume
    .type sv39_probe_store, @function
sv39_probe_store:
sv39_probe_store_pc:
    sd a1, 0(a0)
sv39_probe_store_resume:
    ret
    .size sv39_probe_store, . - sv39_probe_store

    .globl sv39_probe_exec
    .globl sv39_probe_exec_resume
    .type sv39_probe_exec, @function
sv39_probe_exec:
    jr a0
sv39_probe_exec_resume:
    ret
    .size sv39_probe_exec, . - sv39_probe_exec
