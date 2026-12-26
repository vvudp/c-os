# Invoked by make dev after ports/prepare.py has checked the source archives.
.DELETE_ON_ERROR:
P := build/ports
M := $(P)/src/musl
V := $(P)/src/vim/src
T := $(P)/src/tcc
R := $(P)/src/rt/lib/builtins
O := $(P)/obj
CLANG ?= clang
LLD ?= ld.lld
TARGET := --target=riscv64-unknown-elf -march=rv64imac_zicsr_zifencei -mabi=lp64 \
          -mno-relax -msmall-data-limit=0
CFLAGS := $(TARGET) -nostdinc -isystem $(M)/sysroot/include -ffreestanding \
          -fno-stack-protector -fno-pic -ffunction-sections -fdata-sections -Os -std=gnu17
PORT_FLAGS := -Iinclude/uapi -Iuser/rv64 -idirafter $(M)/arch/riscv64 \
              -D_GNU_SOURCE -Wall -Wextra -Werror
VIM_FLAGS := -I$(V) -I$(V)/proto -DHAVE_CONFIG_H -D_GNU_SOURCE -Dmain=vim_main
VIM_NAMES := $(shell sed -n '/^BASIC_SRC =/,/OS_EXTRA_SRC/p' $(V)/Makefile | grep -oE '[a-z0-9_]+\.c')
VIM_OBJECTS := $(addprefix $(O)/vim/,$(VIM_NAMES:.c=.o))

.PHONY: programs
programs: $(P)/vim.elf $(P)/cc.elf $(P)/crt.o

# Never install target headers on the host. Build this private libc once for
# both tools. Source/config changes replace the generated package directory.
$(M)/lib/libc.a $(M)/sysroot/include/stdio.h &: $(M)/.prepared
	$(MAKE) -s -C $(M) CC="$(CLANG)" prefix="$(abspath $(M)/sysroot)" lib/libc.a install-headers

$(O)/vim/%.o: $(V)/%.c $(V)/../.prepared ports/Makefile
	@mkdir -p $(@D)
	$(CLANG) $(CFLAGS) $(VIM_FLAGS) -c $< -o $@
$(O)/vim/pathdef.o: ports/vim_paths.c $(V)/../.prepared ports/Makefile
	@mkdir -p $(@D)
	$(CLANG) $(CFLAGS) $(VIM_FLAGS) -c $< -o $@

$(T)/tccdefs_.h: $(T)/.prepared
	$(CLANG) -DC2STR $(T)/conftest.c -o $(T)/c2str
	$(T)/c2str $(T)/include/tccdefs.h $@
$(O)/libtcc.o: $(T)/libtcc.c $(T)/tccdefs_.h ports/Makefile
	@mkdir -p $(@D)
	$(CLANG) $(CFLAGS) -DONE_SOURCE=1 -c $< -o $@

# The tools themselves need software floating point, including long double.
BUILTINS := $(foreach ty,sf df tf,$(foreach op,add sub mul div,$(op)$(ty)3) compare$(ty)2 \
            $(foreach i,si di,float$(i)$(ty) floatun$(i)$(ty) fix$(ty)$(i) fixuns$(ty)$(i))) \
            extendsfdf2 extendsftf2 extenddftf2 truncdfsf2 trunctfdf2 trunctfsf2 \
            fp_mode clzdi2 clzsi2 clzti2 multi3 udivti3 umodti3 udivmodti4
BUILTIN_OBJS := $(addprefix $(O)/rt/,$(addsuffix .o,$(BUILTINS)))
$(O)/rt/%.o: $(R)/%.c $(P)/src/rt/.prepared ports/Makefile
	@mkdir -p $(@D)
	$(CLANG) $(CFLAGS) -c $< -o $@
$(O)/builtins.a: $(BUILTIN_OBJS)
	llvm-ar rcs $@ $^

PORT_COMMON := $(O)/entry.o $(O)/rv64/syscalls.o
PORT_OBJS := $(PORT_COMMON) $(O)/editor.o $(O)/cc.o
$(O)/cc.o: PORT_FLAGS += -I$(T)
$(O)/rv64/syscalls.o: PORT_FLAGS += -Iplatform/qemu-virt
$(PORT_OBJS) $(VIM_OBJECTS) $(O)/libtcc.o $(BUILTIN_OBJS): $(M)/sysroot/include/stdio.h
$(PORT_OBJS): $(O)/%.o: ports/%.c ports/Makefile
	@mkdir -p $(@D)
	$(CLANG) $(CFLAGS) $(PORT_FLAGS) -MMD -MP -c $< -o $@
$(O)/start.o: user/rv64/crt0.S include/uapi/cos/syscall.h ports/Makefile
	@mkdir -p $(@D)
	$(CLANG) $(TARGET) -Iinclude/uapi -Dmain=ports_start -c $< -o $@

COMMON := $(O)/start.o $(PORT_COMMON) $(M)/lib/libc.a $(O)/builtins.a
$(P)/vim.elf: $(O)/editor.o $(VIM_OBJECTS)
$(P)/cc.elf: $(O)/cc.o $(O)/libtcc.o
$(P)/vim.elf $(P)/cc.elf: $(COMMON) user/rv64/user.ld
	$(LLD) -m elf64lriscv --no-relax --gc-sections --strip-all -T user/rv64/user.ld \
	    -o $@ $(filter %.o %.a,$^)

# The native linker reads a single relocatable object. Use PC-relative
# addressing and omit compressed relocations in this object.
CRT_FLAGS := --target=riscv64-unknown-elf -march=rv64ima_zicsr_zifencei -mabi=lp64 -mno-relax \
             -mcmodel=medany -msmall-data-limit=0 -fno-stack-protector -ffreestanding -fno-builtin \
             -fno-pic -Os -std=c17 -Wall -Wextra -Werror -Iinclude/uapi -Iuser/include -Iuser/rv64 -Iinclude
$(O)/crt/entry.o: user/rv64/crt0.S
$(O)/crt/libc.o: user/libc.c
$(O)/crt/memory.o: lib/memory.c
$(O)/crt/runtime.o: ports/runtime.c
CRT_OBJS := $(addprefix $(O)/crt/,entry.o libc.o memory.o runtime.o)
$(CRT_OBJS): ports/Makefile
	@mkdir -p $(@D)
	$(CLANG) $(CRT_FLAGS) -MMD -MP -c $(filter %.S %.c,$^) -o $@
$(P)/crt.o: $(CRT_OBJS)
	$(LLD) -m elf64lriscv --no-relax -r -o $@ $^

-include $(PORT_OBJS:.o=.d) $(CRT_OBJS:.o=.d)
