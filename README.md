# C-OS

C-OS 是以 freestanding C17 开发的模块化宏内核。当前实现启动 1–8 个 hart 的 QEMU RISC-V 64 `virt`，并通过 OpenSBI 进入 S 态 C 内核。

## 构建与运行

主机需要 Clang/LLVM、LLD、GNU Make 4.3 或以上、Python 3.9 或以上和带 RV64 OpenSBI 固件的 `qemu-system-riscv64`。`make test` 还需要设备树编译器 `dtc`。

```sh
make
make run
make test
make test-smp
make debug
```

- `make` 生成 `build/kernel.elf` 和仓库根目录的 `compile_commands.json`。在 VS Code 中用 clangd 打开仓库根目录可读取该数据库。用户态源码的额外配置见 [VS Code 排查指南](docs/PRINCIPLES.md#vs-code-红线的根因与修正)。
- `make run` 启动普通镜像，执行内置的 `build/user/init.elf`，随后进入用户态 Shell，提示符会显示当前目录，例如 `cos:/tmp$ `。可以试用 `cd -`、`pwd`、`clear`、`history` 和 `man shell`。用 Ctrl-C 结束 QEMU。原生 RV64 syscall 约定见 [ABI 文档](docs/ABI.md)。
- `make test` 运行主机 FDT、物理页、内核堆、Sv39、MMIO、内存例程、IRQ 和定时器测试。QEMU 回归覆盖真实 MMIO、保护页、页权限、异常和定时中断。测试镜像经 SBI 关机，输出保存在 `build/boot.log`。普通镜像的串口 shell 测试记录在 `build/shell.log`。
- `make test-smp` 运行四 hart 启动回归，覆盖跨核唤醒、迁移与远端 TLB 失效。可用 `QEMU_CPUS` 指定 `make run` 或 `make test` 的 hart 数。
- `make debug` 暂停 CPU 并监听本机 TCP 1234。另开终端运行 `gdb build/kernel.elf`，执行 `target remote 127.0.0.1:1234`、`hbreak *_start` 和 `continue`。 [QEMU GDB 文档](https://www.qemu.org/docs/master/system/gdb.html)

可用 `OPENSBI=/path/to/fw_dynamic.bin` 选择固件，通过 `QEMU_MEMORY=256M` 修改 RAM，或通过 `BOOT_TIMEOUT=15` 修改测试超时秒数。在无法使用 TCP 的环境中，先运行 `make`，再从 GDB 用 `target remote | make -s debug GDB_ENDPOINT=stdio QEMU_SERIAL=file:build/debug.log` 启动调试。串口写入文件，GDB 协议使用进程管道。

## 在 C-OS 里用 Vim 编写和运行 C 程序

运行 `make -j4 run-dev` 启动可选的 RV64 开发镜像。首次构建会下载并校验 Vim、TinyCC、musl 和 compiler-rt 源码，需要 curl、tar、gzip、xz、patch、llvm-ar 和 llvm-ranlib。缓存、版本和离线构建方法见[移植说明](ports/README.md)。普通构建和 `make test` 不下载这些依赖。

在 C-OS 的 Shell 中可以直接编译示例，预期输出为 `Hello, C-OS! 6 * 7 = 42`。

```sh
cd /tmp
cc /examples/hello.c -o hello
./hello
vim demo.c
```

在 Vim 中按 `i`，输入以下程序。

```c
#include <stdio.h>

int main(void)
{
    puts("Hello from Vim");
    return 0;
}
```

按 Esc，输入 `:wq` 并回车。回到 Shell 后运行 `cc demo.c -o demo` 和 `./demo`。可用 `man vim` 和 `man cc` 查看用法。

**文件只保存在内存中，退出 QEMU 或重启会丢失。** 当前使用固定 80×24 的串口终端和 Vim Tiny。`cc` 支持整数 C 程序、多源文件静态链接及一组精简的头文件和库函数。`make test-dev` 会在独立的虚拟机中验证编辑、编译和执行。

## 原理与开发环境

[原理与开发环境指南](docs/PRINCIPLES.md) 从启动到 Shell 串讲现有机制，并解释 QEMU 与实板的区别、头文件查找、VS Code 跳转和用户态红线的排查方法。

## 启动路径与文件

OpenSBI 从 M 态交接至 `0x80200000` 的 S 态入口 `_start`，寄存器 `a0` 和 `a1` 分别携带 hart ID 与 DTB 物理地址。QEMU `virt` 的 DRAM 起点为 `0x80000000`，当前链接布局避开底部 2 MiB 的固件区。引导阶段先使用裸地址，建立内核页表后启用 Sv39。 [QEMU virt 启动文档](https://www.qemu.org/docs/master/system/riscv/virt.html)

| 文件 | 作用 |
| --- | --- |
| [arch/riscv64/start.S](arch/riscv64/start.S) | 屏蔽 S 态中断，将 `sp` 指向启动栈顶，安装致命陷阱入口，清零 `[__bss_start, __bss_end)`，保留固件入参后进入平台 C 入口。 |
| [platform/qemu-virt/kernel.ld](platform/qemu-virt/kernel.ld) | 指定 ELF 入口和加载地址，安排可执行文本、只读数据和可写内存。16 KiB 启动栈位于独立的 `NOLOAD` 区间，从 16 字节对齐的栈顶向低地址增长。栈归唯一启动 hart 使用。 |
| [platform/qemu-virt/boot.c](platform/qemu-virt/boot.c) | 接收固件入参并调用通用 C 入口，记录 hart、DTB 地址和 SBI 版本。普通镜像完成后等待，测试镜像通过 SBI 关机。致命陷阱输出原因与故障 PC。 |
| [platform/qemu-virt/early_uart.c](platform/qemu-virt/early_uart.c) | 用带超时上限的轮询访问 OpenSBI 已初始化的 16550 UART。临时早期控制台使用当前板卡固定 MMIO 地址 `0x10000000`。 |
| [arch/riscv64/sbi.c](arch/riscv64/sbi.c) | 封装 S 态 `ecall`，提供 BASE 版本查询和 SRST 关机。 [SBI 调用约定](https://github.com/riscv-non-isa/riscv-sbi-doc/blob/master/src/binary-encoding.adoc) · [SBI SRST](https://github.com/riscv-non-isa/riscv-sbi-doc/blob/master/src/ext-sys-reset.adoc) |
| [kernel/main.c](kernel/main.c) | 通用 C17 内核入口，读取 BSS 探针并输出启动日志。 |
| [arch/riscv64/trap_entry.S](arch/riscv64/trap_entry.S)、[arch/riscv64/trap.c](arch/riscv64/trap.c) | 陷阱栈、寄存器现场、异常和中断分发，以及 `sret` 返回。 |
| [kernel/irq.c](kernel/irq.c)、[kernel/timer.c](kernel/timer.c)、[arch/riscv64/timer.c](arch/riscv64/timer.c) | 通用 IRQ 注册和分发、单次事件管理及 SBI TIME 硬件后端。 |
| [lib/memory.c](lib/memory.c) | 提供 `memcpy`、`memmove`、`memset` 和 `memcmp`，供 freestanding 内核链接。 |
| [lib/fdt.c](lib/fdt.c)、[platform/qemu-virt/memory.c](platform/qemu-virt/memory.c) | 解析物理 RAM 与 FDT 保留区，补充固件、内核与 DTB 自身的保留区。 |
| [mm/boot_memory.c](mm/boot_memory.c)、[mm/page.c](mm/page.c) | 提供引导分配器、页描述符，以及以 4 KiB 为单位的 Buddy 物理页分配与回收。 |
| [mm/address_space.c](mm/address_space.c)、[arch/riscv64/sv39.c](arch/riscv64/sv39.c)、[platform/qemu-virt/vm.c](platform/qemu-virt/vm.c) | 通用地址空间生命周期、映射与跨核 TLB 同步，Sv39 页表后端，以及 virt 启动映射。 |
| [mm/heap.c](mm/heap.c)、[mm/ioremap.c](mm/ioremap.c)、[mm/memory_stats.c](mm/memory_stats.c) | 内核堆、带保护页的 MMIO 映射，以及物理页、堆和 MMIO 使用快照。 |
| [kernel/sched.c](kernel/sched.c)、[arch/riscv64/switch.S](arch/riscv64/switch.S) | Per-CPU FIFO Round-robin、跨核唤醒与迁移、退出回收与 RV64 上下文切换。 |
| [Makefile](Makefile)、[tools/compile_commands.py](tools/compile_commands.py) | 使用 Clang 交叉编译、LLD 静态链接，合并 Clang 的 `-MJ` 片段生成 clangd 数据库。 |
| [tests/boot.py](tests/boot.py)、[tests/memory.c](tests/memory.c) | 验证启动标记顺序、QEMU 退出与超时，测试内存例程的重叠、零长度和无符号字节比较。 |

设计和后续任务见 [总体架构](docs/ARCHITECTURE.md)、[路线图](docs/ROADMAP.md)、[VFS 设计](docs/VFS.md) 和 [当前状态](docs/STATUS.md)。
