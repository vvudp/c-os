ARCH = riscv64
AR = llvm-ar
RANLIB = llvm-ranlib
CFLAGS = --target=riscv64-unknown-elf -march=rv64imac_zicsr_zifencei -mabi=lp64 -mno-relax -msmall-data-limit=0 -ffunction-sections -fdata-sections -fno-stack-protector -fno-pic -Qunused-arguments -Wno-deprecated-non-prototype -Wno-shift-op-parentheses -Wno-string-plus-int -Wno-parentheses -Wno-dangling-else
