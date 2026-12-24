.DEFAULT_GOAL := all
.DELETE_ON_ERROR:

CLANG ?= clang
LLD ?= ld.lld
DTC ?= dtc
PYTHON ?= python3
QEMU ?= qemu-system-riscv64
OPENSBI ?= default
QEMU_MEMORY ?= 128M
QEMU_CPUS ?= 1
QEMU_SERIAL ?= stdio
GDB_PORT ?= 1234
GDB_ENDPOINT ?= tcp:127.0.0.1:$(GDB_PORT)
BOOT_TIMEOUT ?= 10

BUILD := build
KERNEL := $(BUILD)/kernel.elf
TEST_KERNEL := $(BUILD)/kernel-test.elf
LINKER_SCRIPT := platform/qemu-virt/kernel.ld

TARGET_FLAGS := --target=riscv64-unknown-elf -march=rv64imac_zicsr -mabi=lp64 \
                -mcmodel=medany -mno-relax -msmall-data-limit=0
INCLUDES := -Iinclude -Iarch/riscv64/include
KERNEL_CFLAGS := -std=c17 -ffreestanding -fno-builtin -fno-stack-protector -fno-pic \
                 -O2 -g -Wall -Wextra -Werror

SOURCES_C := arch/riscv64/context.c arch/riscv64/cpu.c arch/riscv64/sbi.c arch/riscv64/sv39.c arch/riscv64/sv39_hw.c \
             arch/riscv64/timer.c arch/riscv64/trap.c \
             kernel/early_console.c kernel/irq.c kernel/main.c kernel/sched.c kernel/sync.c \
             kernel/timer.c kernel/workqueue.c \
             lib/fdt.c lib/memory.c mm/address_space.c mm/boot_memory.c mm/heap.c mm/ioremap.c \
             mm/memory_stats.c mm/page.c \
             platform/qemu-virt/boot.c platform/qemu-virt/early_uart.c platform/qemu-virt/memory.c \
             platform/qemu-virt/vm.c
SOURCES_ASM := arch/riscv64/start.S arch/riscv64/switch.S arch/riscv64/trap_entry.S
OBJECTS := $(SOURCES_ASM:%.S=$(BUILD)/%.o) $(SOURCES_C:%.c=$(BUILD)/%.o)
TEST_BOOT := $(BUILD)/test/platform-boot.o
TEST_PROBES := $(BUILD)/tests/trap.o $(BUILD)/tests/trap_probe.o $(BUILD)/tests/physical_target.o \
               $(BUILD)/tests/sv39_target.o $(BUILD)/tests/sv39_probe.o \
               $(BUILD)/tests/sched_target.o $(BUILD)/tests/sched_probe.o $(BUILD)/tests/wait_target.o \
               $(BUILD)/tests/sync_target.o $(BUILD)/tests/workqueue_target.o $(BUILD)/tests/smp_target.o
TEST_OBJECTS := $(filter-out $(BUILD)/platform/qemu-virt/boot.o,$(OBJECTS)) $(TEST_BOOT) $(TEST_PROBES)
COMPILE_FRAGMENTS := $(OBJECTS:.o=.json)

QEMU_FLAGS := -machine virt -accel tcg -cpu rv64 -smp $(QEMU_CPUS) -m $(QEMU_MEMORY) \
              -bios "$(OPENSBI)" -display none -serial "$(QEMU_SERIAL)" -monitor none -no-reboot

.PHONY: all run debug test test-smp
all: $(KERNEL) compile_commands.json

$(BUILD)/%.o $(BUILD)/%.json &: %.c Makefile
	@mkdir -p "$(@D)"
	$(CLANG) $(TARGET_FLAGS) $(INCLUDES) $(KERNEL_CFLAGS) -MMD -MP -MF "$(BUILD)/$*.d" \
	    -MJ "$(BUILD)/$*.json" -c "$<" -o "$(BUILD)/$*.o"

$(BUILD)/%.o $(BUILD)/%.json &: %.S Makefile
	@mkdir -p "$(@D)"
	$(CLANG) $(TARGET_FLAGS) $(INCLUDES) -g -MMD -MP -MF "$(BUILD)/$*.d" \
	    -MJ "$(BUILD)/$*.json" -c "$<" -o "$(BUILD)/$*.o"

$(TEST_BOOT): platform/qemu-virt/boot.c Makefile
	@mkdir -p "$(@D)"
	$(CLANG) $(TARGET_FLAGS) $(INCLUDES) $(KERNEL_CFLAGS) -DCOS_BOOT_TEST \
	    -MMD -MP -c "$<" -o "$@"

$(KERNEL): $(OBJECTS) $(LINKER_SCRIPT) Makefile
	$(LLD) -m elf64lriscv --no-relax --no-undefined -T "$(LINKER_SCRIPT)" -o "$@" $(OBJECTS)

$(TEST_KERNEL): $(TEST_OBJECTS) $(LINKER_SCRIPT) Makefile
	$(LLD) -m elf64lriscv --no-relax --no-undefined -T "$(LINKER_SCRIPT)" -o "$@" $(TEST_OBJECTS)

compile_commands.json: $(COMPILE_FRAGMENTS) tools/compile_commands.py
	$(PYTHON) tools/compile_commands.py "$@" $(COMPILE_FRAGMENTS)

run: all
	$(QEMU) $(QEMU_FLAGS) -kernel "$(KERNEL)"

debug: all
	$(QEMU) $(QEMU_FLAGS) -kernel "$(KERNEL)" -S -gdb "$(GDB_ENDPOINT)"

$(BUILD)/test/memory: tests/memory.c lib/memory.c include/cos/memory.h Makefile
	@mkdir -p "$(@D)"
	$(CLANG) -std=c17 -O2 -fno-builtin -Wall -Wextra -Werror -Iinclude \
	    -Dmemcpy=cos_test_memcpy -Dmemmove=cos_test_memmove \
	    -Dmemset=cos_test_memset -Dmemcmp=cos_test_memcmp \
	    tests/memory.c lib/memory.c -o "$@"

$(BUILD)/test/irq-timer: tests/irq_timer.c kernel/irq.c kernel/timer.c \
                        include/cos/cpu.h include/cos/irq.h include/cos/timer.h Makefile
	@mkdir -p "$(@D)"
	$(CLANG) -std=c17 -O2 -Wall -Wextra -Werror -Iinclude \
	    tests/irq_timer.c kernel/irq.c kernel/timer.c -o "$@"

$(BUILD)/test/physical-memory: tests/physical_memory.c lib/fdt.c mm/boot_memory.c mm/page.c \
                              include/cos/fdt.h include/cos/boot_memory.h include/cos/page.h \
                              include/cos/cpu.h include/cos/irq.h include/cos/spinlock.h \
                              include/cos/memory.h Makefile
	@mkdir -p "$(@D)"
	$(CLANG) -std=c17 -O2 -Wall -Wextra -Werror -Iinclude \
	    tests/physical_memory.c lib/fdt.c mm/boot_memory.c mm/page.c -o "$@"

$(BUILD)/test/physical-memory.dtb: tests/physical-memory.dts Makefile
	@mkdir -p "$(@D)"
	$(DTC) -I dts -O dtb -o "$@" "$<"

$(BUILD)/test/buddy: tests/buddy.c mm/boot_memory.c mm/page.c include/cos/boot_memory.h \
                     include/cos/page.h include/cos/irq.h include/cos/spinlock.h Makefile
	@mkdir -p "$(@D)"
	$(CLANG) -std=c17 -O2 -Wall -Wextra -Werror -Iinclude \
	    tests/buddy.c mm/boot_memory.c mm/page.c -o "$@"

$(BUILD)/test/sv39: tests/sv39.c mm/address_space.c mm/ioremap.c arch/riscv64/sv39.c \
                    arch/riscv64/sv39_hw.h include/cos/ioremap.h \
                    include/cos/address_space.h include/cos/arch_mmu.h include/cos/boot_memory.h \
                    include/cos/cpu.h include/cos/irq.h include/cos/spinlock.h \
                    arch/riscv64/include/riscv_cpu.h include/cos/memory.h Makefile
	@mkdir -p "$(@D)"
	$(CLANG) -std=c17 -O2 -Wall -Wextra -Werror $(INCLUDES) -Iarch/riscv64 \
	    tests/sv39.c mm/address_space.c mm/ioremap.c arch/riscv64/sv39.c -o "$@"

$(BUILD)/test/heap: tests/heap.c mm/heap.c mm/boot_memory.c mm/page.c include/cos/heap.h \
                    include/cos/boot_memory.h include/cos/page.h include/cos/irq.h \
                    include/cos/spinlock.h Makefile
	@mkdir -p "$(@D)"
	$(CLANG) -std=c17 -O2 -Wall -Wextra -Werror -Iinclude \
	    tests/heap.c mm/heap.c mm/boot_memory.c mm/page.c -o "$@"

test: all $(TEST_KERNEL) $(BUILD)/test/memory $(BUILD)/test/irq-timer \
      $(BUILD)/test/physical-memory $(BUILD)/test/physical-memory.dtb $(BUILD)/test/buddy \
      $(BUILD)/test/sv39 $(BUILD)/test/heap
	$(BUILD)/test/memory
	$(BUILD)/test/irq-timer
	$(BUILD)/test/physical-memory $(BUILD)/test/physical-memory.dtb
	$(BUILD)/test/buddy
	$(BUILD)/test/heap
	$(BUILD)/test/sv39
	$(PYTHON) tests/boot.py --memory-tests --vm-tests --mm-tests --trap-tests --sched-tests \
	    --cpus "$(QEMU_CPUS)" --timeout "$(BOOT_TIMEOUT)" \
	    --log "$(BUILD)/boot.log" \
	    -- $(QEMU) $(QEMU_FLAGS) -kernel "$(TEST_KERNEL)"

test-smp:
	$(MAKE) test QEMU_CPUS=4

-include $(OBJECTS:.o=.d) $(TEST_BOOT:.o=.d) $(TEST_PROBES:.o=.d)
