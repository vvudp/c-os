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

TARGET_FLAGS := --target=riscv64-unknown-elf -march=rv64imac_zicsr_zifencei -mabi=lp64 \
                -mcmodel=medany -mno-relax -msmall-data-limit=0
INCLUDES := -Iinclude -Iarch/riscv64/include
KERNEL_CFLAGS := -std=c17 -ffreestanding -fno-builtin -fno-stack-protector -fno-pic \
                 -O2 -g -Wall -Wextra -Werror
USER_INCLUDES := -Iinclude/uapi -Iuser/rv64 -Iuser/include
USER_CFLAGS := $(KERNEL_CFLAGS) -fno-unwind-tables -fno-asynchronous-unwind-tables
USER_LD := user/rv64/user.ld
USER_INIT := $(BUILD)/user/init-blob.o
USER_SHELL := $(BUILD)/user/shell-blob.o
USER_ECHO := $(BUILD)/user/echo-blob.o
USER_MAN := $(BUILD)/user/man-blob.o
USER_FIXTURE := $(BUILD)/user/fixture-blob.o

ifeq ($(BUILD),build/dev)
KERNEL_CFLAGS += -DCOS_DEVELOPMENT
USER_CFLAGS += -DCOS_DEVELOPMENT
$(BUILD)/platform/qemu-virt/boot.o: INCLUDES += -Iports
DEV_FILES := $(BUILD)/ports/files.o
$(DEV_FILES): ports/files.inc ports/hello.c build/ports/vim.elf build/ports/cc.elf \
              build/ports/crt.o $(wildcard ports/include/*.h)
endif

SOURCES_C := arch/riscv64/context.c arch/riscv64/cpu.c arch/riscv64/mmio.c arch/riscv64/sbi.c arch/riscv64/sv39.c arch/riscv64/sv39_hw.c \
             arch/riscv64/timer.c arch/riscv64/trap.c arch/riscv64/user.c \
             drivers/core.c drivers/resource.c drivers/tty.c drivers/uart16550.c \
             fs/vfs.c fs/tmpfs.c fs/devfs.c fs/pipe.c \
             kernel/early_console.c kernel/irq.c kernel/main.c kernel/process.c kernel/process_io.c kernel/process_vm.c kernel/sched.c kernel/sync.c \
             kernel/timer.c kernel/workqueue.c \
             lib/elf.c lib/fdt.c lib/memory.c mm/address_space.c mm/boot_memory.c mm/heap.c mm/ioremap.c \
             mm/memory_stats.c mm/page.c \
             platform/qemu-virt/boot.c platform/qemu-virt/early_uart.c platform/qemu-virt/memory.c \
             platform/qemu-virt/vm.c
SOURCES_ASM := arch/riscv64/start.S arch/riscv64/switch.S arch/riscv64/trap_entry.S
OBJECTS := $(SOURCES_ASM:%.S=$(BUILD)/%.o) $(SOURCES_C:%.c=$(BUILD)/%.o)
TEST_BOOT := $(BUILD)/test/platform-boot.o
TEST_PROBES := $(BUILD)/tests/trap.o $(BUILD)/tests/trap_probe.o $(BUILD)/tests/physical_target.o \
               $(BUILD)/tests/sv39_target.o $(BUILD)/tests/sv39_probe.o \
               $(BUILD)/tests/sched_target.o $(BUILD)/tests/sched_probe.o $(BUILD)/tests/wait_target.o \
               $(BUILD)/tests/sync_target.o $(BUILD)/tests/workqueue_target.o $(BUILD)/tests/smp_target.o \
               $(BUILD)/tests/user_target.o $(BUILD)/tests/vfs_target.o $(BUILD)/tests/device_target.o $(BUILD)/tests/tty_target.o
TEST_OBJECTS := $(filter-out $(BUILD)/platform/qemu-virt/boot.o,$(OBJECTS)) $(TEST_BOOT) $(TEST_PROBES)
COMPILE_FRAGMENTS := $(OBJECTS:.o=.json)

QEMU_FLAGS := -machine virt -accel tcg -cpu rv64 -smp $(QEMU_CPUS) -m $(QEMU_MEMORY) \
              -bios "$(OPENSBI)" -display none -serial "$(QEMU_SERIAL)" -monitor none -no-reboot

.PHONY: all run debug test test-smp
all: $(KERNEL) $(BUILD)/user/init.elf $(BUILD)/user/shell.elf compile_commands.json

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

$(BUILD)/user/crt0.o: user/rv64/crt0.S include/uapi/cos/syscall.h Makefile
	@mkdir -p "$(@D)"
	$(CLANG) $(TARGET_FLAGS) $(USER_INCLUDES) -c "$<" -o "$@"

$(BUILD)/user/%.o: user/%.c user/include/coslib.h user/rv64/syscall.h include/uapi/cos/syscall.h include/uapi/cos/fs.h include/uapi/cos/process.h Makefile
	@mkdir -p "$(@D)"
	$(CLANG) $(TARGET_FLAGS) $(USER_INCLUDES) $(USER_CFLAGS) -c "$<" -o "$@"

$(BUILD)/user/fixture.o: tests/user_fixture.c user/include/coslib.h user/rv64/syscall.h include/uapi/cos/syscall.h include/uapi/cos/fs.h include/uapi/cos/process.h Makefile
	@mkdir -p "$(@D)"
	$(CLANG) $(TARGET_FLAGS) $(USER_INCLUDES) $(USER_CFLAGS) -c "$<" -o "$@"

$(BUILD)/user/memory.o: lib/memory.c include/cos/memory.h Makefile
	@mkdir -p "$(@D)"
	$(CLANG) $(TARGET_FLAGS) -Iinclude $(USER_CFLAGS) -c "$<" -o "$@"

$(BUILD)/user/shell.o $(BUILD)/user/line_edit.o: user/line_edit.h
$(BUILD)/user/shell.elf: $(BUILD)/user/line_edit.o

$(BUILD)/user/%.elf: $(BUILD)/user/crt0.o $(BUILD)/user/%.o $(BUILD)/user/libc.o $(BUILD)/user/memory.o $(USER_LD) Makefile
	$(LLD) -m elf64lriscv --no-relax --no-undefined --strip-debug -T "$(USER_LD)" -o "$@" $(filter %.o,$^)

$(BUILD)/user/%-blob.o: user/rv64/embed.S $(BUILD)/user/%.elf Makefile
	$(CLANG) $(TARGET_FLAGS) -DUSER_IMAGE=user_$*_elf -DUSER_IMAGE_END=user_$*_elf_end \
	    -DUSER_ELF='"$(BUILD)/user/$*.elf"' -c "$<" -o "$@"

$(KERNEL): $(OBJECTS) $(USER_INIT) $(USER_SHELL) $(USER_ECHO) $(USER_MAN) $(DEV_FILES) $(LINKER_SCRIPT) Makefile
	$(LLD) -m elf64lriscv --no-relax --no-undefined -T "$(LINKER_SCRIPT)" -o "$@" $(filter %.o,$^)

$(TEST_KERNEL): $(TEST_OBJECTS) $(USER_INIT) $(USER_FIXTURE) $(USER_ECHO) $(USER_MAN) $(LINKER_SCRIPT) Makefile
	$(LLD) -m elf64lriscv --no-relax --no-undefined -T "$(LINKER_SCRIPT)" -o "$@" \
	    $(TEST_OBJECTS) $(USER_INIT) $(USER_FIXTURE) $(USER_ECHO) $(USER_MAN)

compile_commands.json: $(COMPILE_FRAGMENTS) tools/compile_commands.py
	$(PYTHON) tools/compile_commands.py "$@" $(COMPILE_FRAGMENTS)

run: all
	$(QEMU) $(QEMU_FLAGS) -kernel "$(KERNEL)"

.PHONY: dev run-dev test-dev
dev:
	$(PYTHON) ports/prepare.py
	$(MAKE) -f ports/Makefile programs
	$(MAKE) BUILD=build/dev build/dev/kernel.elf

run-dev: dev
	$(QEMU) $(QEMU_FLAGS) -kernel build/dev/kernel.elf

test-dev: dev
	$(PYTHON) tests/shell.py --development --timeout "$(BOOT_TIMEOUT)" --log build/dev/shell.log \
	    -- $(QEMU) $(QEMU_FLAGS) -kernel build/dev/kernel.elf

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
	$(PYTHON) tests/boot.py --memory-tests --vm-tests --mm-tests --trap-tests --sched-tests --user-tests --vfs-tests --device-tests \
	    --cpus "$(QEMU_CPUS)" --timeout "$(BOOT_TIMEOUT)" \
	    --log "$(BUILD)/boot.log" \
	    -- $(QEMU) $(QEMU_FLAGS) -kernel "$(TEST_KERNEL)"
	$(PYTHON) tests/shell.py --timeout "$(BOOT_TIMEOUT)" --log "$(BUILD)/shell.log" \
	    -- $(QEMU) $(QEMU_FLAGS) -kernel "$(KERNEL)"

test-smp:
	$(MAKE) test QEMU_CPUS=4

-include $(OBJECTS:.o=.d) $(TEST_BOOT:.o=.d) $(TEST_PROBES:.o=.d)
