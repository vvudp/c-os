# C-OS 原理与开发环境指南

本文以仓库中 RV64 QEMU `virt` 的实现为准。可以边阅读边运行 `make run`，从串口 Shell 的提示符一路追到 CPU 陷阱、内存管理和 UART。公开调用的精确约定见 [ABI](ABI.md)，规划和历史验证记录分别见 [路线图](ROADMAP.md) 和 [当前状态](STATUS.md)。

- 想理解从开机到 Shell 的全过程，先看 [启动与调试](#从源码到第一条指令)。
- 想读懂内核实现，按 [内存](#物理内存与虚拟内存)、[陷阱与调度](#陷阱中断与调度)、[进程](#用户程序与系统调用)、[文件和设备](#文件系统设备与串口) 的顺序阅读。
- 想快速定位 VS Code 红线，直接看 [复现和修正](#vs-code-红线的根因与修正)，预处理规则见 [头文件查找](#头文件查找与符号跳转)。

## 系统分层

C-OS 是 freestanding C17 的模块化宏内核。内存、调度、文件系统和驱动按内部接口划分，在构建时一起链接进一个内核 ELF，运行于 RISC-V S 态。用户程序各自链接为 ELF，在 U 态通过约定的 syscall 请求内核服务。OpenSBI 是固件，运行在 M 态。M、S、U 是同一个客户机 CPU 的权限层级，QEMU 进程则运行在宿主机操作系统中。

| 目录 | 实现责任 | 阅读入口 |
| --- | --- | --- |
| `arch/riscv64/` | 指令集相关的启动、寄存器现场、Sv39、SBI、MMIO 访问和核间通知 | [start.S](../arch/riscv64/start.S)、[trap.c](../arch/riscv64/trap.c) |
| `platform/qemu-virt/` | 把固件交接和板级地址转换成内核可用的内存和设备描述，并编排启动 | [boot.c](../platform/qemu-virt/boot.c)、[virt_devices.h](../platform/qemu-virt/virt_devices.h) |
| `mm/`、`lib/` | 物理页、页表接口、内核堆、MMIO 映射、ELF/FDT 解析和基础内存函数 | [page.c](../mm/page.c)、[address_space.c](../mm/address_space.c)、[elf.c](../lib/elf.c) |
| `kernel/` | IRQ、定时事件、调度、同步、进程与 syscall 分派 | [sched.c](../kernel/sched.c)、[process.c](../kernel/process.c) |
| `fs/`、`drivers/` | 路径和文件接口、tmpfs、devfs、pipe，以及设备生命周期、TTY 和 16550 UART | [vfs.c](../fs/vfs.c)、[core.c](../drivers/core.c)、[tty.c](../drivers/tty.c) |
| `include/cos/`、`include/uapi/cos/` | 前者给内核模块使用，后者定义 syscall 编号、标志和用户可见数据布局 | [内核 process.h](../include/cos/process.h)、[UAPI process.h](../include/uapi/cos/process.h) |
| `user/` | 用户入口、最小 libc、init、Shell、echo、man | [crt0.S](../user/rv64/crt0.S)、[coslib.h](../user/include/coslib.h)、[shell.c](../user/shell.c) |

一个贯穿全文的例子是向终端输出一行文字。Shell 调用用户态 `write`，libc 发出 `ecall`，内核从描述符表找到 devfs 上的控制台文件，经 TTY 和 16550 驱动写客户机物理 MMIO。QEMU 的 UART 模型接收这次写操作，再把对应字节送给宿主终端。这个路径同时跨越用户态、内核态、设备模型和主客机边界。

## 从源码到第一条指令

### 交叉编译、链接和程序嵌入

执行 `make` 的主机和执行内核的目标机可以使用不同的指令集。[Makefile](../Makefile) 用 GNU Make 4.3 及以上支持的 grouped target `&:` 表示同一次 Clang 调用同时生成内核目标文件和编译命令片段。主要参数如下。

| 参数 | 对当前构建的含义 |
| --- | --- |
| `--target=riscv64-unknown-elf` | 生成裸目标 RV64 ELF 对象，编译器据此选目标预定义宏和工具链资源 |
| `-march=rv64imac_zicsr_zifencei -mabi=lp64` | 规定可生成的指令和整数调用约定，用户态与内核共享该目标数据模型 |
| `-std=c17 -ffreestanding -fno-builtin` | 使用 C17 的独立环境，降低对宿主运行时和库函数特殊处理的依赖 |
| `-mcmodel=medany -mno-relax -msmall-data-limit=0` | 使用适合本布局的 PC 相对寻址，关闭链接松弛和小数据区优化 |
| `-g -Wall -Wextra -Werror` | 保存调试信息，构建时将编译器警告视作错误 |

Freestanding 的内核从汇编入口开始，没有宿主提供的 `main` 调用环境。`<stdint.h>`、`<stddef.h>` 等仍可来自编译器资源头目录，字符串和内存例程由项目提供。用户态最小 libc 也由项目自己链接，具体函数可见 [libc.c](../user/libc.c) 和 [memory.c](../lib/memory.c)。

内核和用户 ELF 在两个链接地址空间中生成。LLD 按 [kernel.ld](../platform/qemu-virt/kernel.ld) 将内核入口放在 `0x80200000`，按 [user.ld](../user/rv64/user.ld) 将用户入口放在虚拟地址 `0x10000`。两个 ELF 都可以有名为 `_start` 的符号。各用户程序先独立链接，再由 [embed.S](../user/rv64/embed.S) 用 `.incbin` 将 ELF 文件当作字节数组嵌入内核。平台代码通过首尾符号定位字节区间。启动时 init 和 Shell 从嵌入字节装载，echo 和 man 的 ELF 则写入 tmpfs 的 `/bin` 供 `execve` 打开。Make 可能自动清理中间文件，所以 `build/user/` 下个别 ELF 没有保留下来，也可以已经嵌入内核。

用下面的命令看 ELF 头和实际加载段。程序头中的 `FileSiz` 和 `MemSiz` 分别描述文件字节数与加载所需的内存字节数，差值可体现零初始化存储。段权限 `R E`、`R`、`RW` 对应代码、只读数据和可写数据。

```sh
make
llvm-readelf -h -l build/kernel.elf
llvm-readelf -h -l -n build/user/shell.elf
```

### QEMU、OpenSBI 和内核怎样交接

`make run` 启动的是完整机器模拟器 `qemu-system-riscv64`。当前 Makefile 显式指定 `-accel tcg`。TCG 将客户机指令组织成翻译块，动态翻译为宿主可执行代码并缓存。客户机仍按 RV64 的规则观察自己的寄存器、权限级、MMU 和中断。访问客户机普通物理 RAM 时，QEMU 使用宿主内存作为后端。访问 UART 的物理地址时，QEMU 转给设备模型更新寄存器状态和字符后端。客户机物理地址 `0x10000000` 属于 QEMU 机器的地址图。 [QEMU TCG 实现](https://www.qemu.org/docs/master/devel/tcg.html) · [QEMU RISC-V virt](https://www.qemu.org/docs/master/system/riscv/virt.html)

```text
宿主 make run
  → QEMU 创建 virt 的 RV64 hart、RAM、UART 和设备树
  → M 态 OpenSBI 初始化机器并交接给 S 态 _start
  → _start 准备栈、清 BSS、保留 a0/a1 并进入 riscv_virt_boot
  → 陷阱与定时器、物理页、Sv39、堆、调度、次级 hart
  → UART 绑定、tmpfs 根与 devfs 挂载、安装 /bin 下的 ELF
  → 运行 U 态 init，建立 /tmp
  → 普通镜像再运行 U 态 Shell，测试镜像经 SBI 关机
```

- **QEMU 提供板级环境。** `-machine virt -cpu rv64` 选板型和虚拟 CPU，`-m` 与 `-smp` 配置 RAM 和 hart。缺省为 128 MiB、1 hart。`-bios default` 选 QEMU 提供的 OpenSBI，`-kernel` 加载内核 ELF。QEMU 生成的 DTB 描述机器资源，OpenSBI 交接时 `a0` 是启动 hart ID，`a1` 是 DTB 物理地址。多核时应以日志和 DTB 为准，启动 hart 可以是非零编号。 [QEMU virt 启动选项](https://www.qemu.org/docs/master/system/riscv/virt.html)
- **汇编建立 C 运行所需的初始条件。** [start.S](../arch/riscv64/start.S) 屏蔽 S 态 IRQ，设置 16 字节对齐的栈指针和早期致命异常入口，清零 `[__bss_start, __bss_end)`。链接脚本把启动栈和陷阱栈各留 16 KiB，页表建好后栈前的保护页保持未映射。[kernel_main](../kernel/main.c) 打印 `BOOT:ENTRY` 并检查 BSS 探针，大部分编排在 [平台入口](../platform/qemu-virt/boot.c)。
- **SBI 是固件服务 ABI。** 内核通过 S 态 `ecall` 请求固件的 BASE 查询、TIME、HSM 启动次级 hart、IPI、RFENCE 或 SRST。用户程序也使用 `ecall`，由 U 态发起并进入内核的本地 syscall ABI。调用发起时的权限级决定进入哪层，使用的调用号和参数约定也不同。 [SBI 封装](../arch/riscv64/sbi.c) · [RISC-V SBI 规范](https://docs.riscv.org/reference/sbi/index.html)

### 如何运行和观察

以下命令在仓库根目录运行。主机构建与测试用到 Clang/LLVM、LLD、GNU Make、Python、QEMU 及 OpenSBI，`make test` 还用 `dtc` 编译设备树测试夹具。Makefile 允许覆盖 `QEMU`、`OPENSBI`、`QEMU_CPUS`、`QEMU_MEMORY` 和 `BOOT_TIMEOUT`。

```sh
make run
make run QEMU_CPUS=4 QEMU_MEMORY=256M
make test
make test-smp
```

`-display none` 关闭图形显示，`-serial stdio` 将模拟 UART 接到宿主终端，`-monitor none` 关闭 QEMU monitor。`make test` 先运行宿主单测，再用测试 ELF 验证串口标记与 SBI 正常退出，随后用普通 ELF 注入 Shell 指令并校验交互。日志分别是 `build/boot.log` 和 `build/shell.log`，`make test-smp` 使用四 hart 并复用相同日志路径。普通镜像的 `BOOT:PASS` 在 Shell 启动前输出，Shell 退出后客户机可继续空闲。宿主 Ctrl+C 通常终止当前前台 QEMU，TTY 里的 Ctrl+C 编辑功能则要求控制字节实际到达客户机，例如由测试脚本经串口发送。 [启动脚本](../tests/boot.py) · [Shell 脚本](../tests/shell.py)

`make debug` 在上述机器上增加 `-S` 和 GDB stub，默认暂停虚拟 CPU 并监听 `127.0.0.1:1234`。另开终端，用支持 RISC-V 的 GDB 加载符号，连接后控制的是客户机 CPU。

```text
$ gdb build/kernel.elf
(gdb) target remote 127.0.0.1:1234
(gdb) hbreak *_start
(gdb) continue
(gdb) info registers a0 a1 sp pc
(gdb) x/8i $pc
```

要看早期交接，先在 `_start` 对照寄存器与启动日志，再在 `riscv_virt_boot` 核对栈和固件入参。GDB 能借助 ELF 的符号和 DWARF 把运行地址对应到源码。VS Code 的定义跳转属于静态源码分析，稍后会看到它使用的数据。 [QEMU GDB stub](https://www.qemu.org/docs/master/system/gdb.html)

### 和真实硬件的区别

| 方面 | 本项目在 QEMU virt 下 | 移植到真实 RV64 板时 |
| --- | --- | --- |
| CPU | TCG 执行 RV64 指令语义。宿主可能是 x86-64。 | hart 在芯片上执行指令，需核对 ISA 扩展、特权规范和 Sv39 支持。 |
| 上电与装载 | QEMU 设置虚拟机器和固件，由 `-kernel` 预载 ELF。 | 板载 ROM、固件和引导器决定从哪里读镜像、放到哪里、传哪份 DTB。需满足本内核入口和内存布局契约，或者随板更新链接脚本和启动逻辑。 |
| 内存 | 客户机物理 RAM 来自 QEMU 机器配置。 | 板上 DRAM 有真实初始化、保留区、空洞和固件限制。页表算法可沿用，物理内存描述须以板为准。 |
| UART、IRQ 与定时 | 虚拟 16550 在 `0x10000000`，接宿主串口后端。平台按 10 MHz 计时。 | UART 型号、基址、寄存器步长、时钟、引脚、IRQ 拓扑和时基可能不同。主板也可能需要新的外设驱动和中断控制器适配。 |
| 时序和 DMA | TCG 适合验证功能和自动化启动，执行速度和时序受宿主影响。 | 要验证真实缓存一致性、MMIO 排序、中断延迟、DMA 地址与缓存维护、外设错误和并发行为。 |
| 调试 | 串口后端、GDB stub 和可重复的机器参数。 | 常用板载串口或 JTAG 调试链路，还要核对调试探针和固件权限。 |

`virt` 是 QEMU 定义的通用虚拟板。项目当前的实装目标为这块虚拟板，所以生成的 `kernel.elf` 应通过该启动链使用。真实板移植首先要核对固件支持的 SBI 扩展、内核入口、DTB、RAM、UART、时钟和 IRQ，再决定哪些适配能复用。QEMU 的模型可以提供比当前内核使用范围更多的设备，例如 PLIC 和 virtio，代码要完成对应驱动后才能用这些资源。 [QEMU virt 板级说明](https://www.qemu.org/docs/master/system/riscv/virt.html) · [项目路线图](ROADMAP.md)

## 物理内存与虚拟内存

### FDT、引导分配器和 Buddy

FDT 是设备树二进制格式，DTB 是具体传入的那块字节数据。平台限制 DTB 解析窗口，确认其范围位于声明的 RAM 内。[FDT 解析器](../lib/fdt.c) 提取 RAM、保留区和启用的 hart ID。平台额外保护固件低端区域、内核镜像及 DTB 自身。当前 UART 地址和定时频率仍来自板级常量。 [平台内存接入](../platform/qemu-virt/memory.c)

[boot_memory.c](../mm/boot_memory.c) 先把 RAM 减去保留区，得到可分配范围，供页描述符等启动时的大块元数据使用。随后 [page.c](../mm/page.c) 接管其余页，每页 4 KiB，当前支持 order 0 至 18。Buddy 的 `order=n` 表示连续且按块大小对齐的 `2^n` 页。分配从可用的阶取块，必要时逐级对半拆分。释放时只有相邻伙伴同阶、空闲且属于可管理范围，才继续合并。释放接口要求传回块基址和原始阶。物理空洞、保留区和元数据页因此不会被当作跨界连续块。

例如申请四页内核线程栈时需要 order 2。若分配到的来源是 order 3，一半交给线程，另一半留在 order 2 空闲链表。线程退出后，等它的栈已切出才回收。两个半块都空闲时可再合成八页。 [Buddy 单测](../tests/buddy.c) · [物理页目标测试](../tests/physical_target.c)

### Sv39、页权限和 TLB

开启 Sv39 后，访存先凭虚拟地址查页表。规范地址的高位复制 bit 38，低 39 位分为三个 9 位页表索引和一个 12 位页内偏移。每张表 512 项，每项 8 字节，正好一页。C-OS 当前用 4 KiB 叶子页。PTE 中有物理页号、有效与读写执行权限，以及允许 U 态访问的 U 位。比如 Shell 的虚拟入口 `0x10000` 可以映射到 Buddy 提供的任意合适页框，取指时保留虚拟地址的页内偏移。 [RISC-V S 态规范](https://docs.riscv.org/reference/isa/priv/supervisor.html) · [Sv39 后端](../arch/riscv64/sv39.c)

- [address_space.c](../mm/address_space.c) 统一管理创建、切换、查询、映射、替换、改权限、解除映射和销毁。页表页由回调向物理页池申请。映射失败时回滚新分配的页表，已激活的地址空间禁止销毁。根页表地址和模式由 [Sv39 硬件层](../arch/riscv64/sv39_hw.c) 写入 `satp`，当前 ASID 为 0，切换执行 `sfence.vma`。
- [平台 VM](../platform/qemu-virt/vm.c) 保留启动中必须使用的恒等映射，让开启页表前后同一个内核 PC 和栈指针仍然有效。内核代码 RX、只读数据 R、普通可用 RAM RW，启动及陷阱栈保护页空缺。用户空间也建有供陷阱过渡等内核路径使用的 S 态映射，U 位关闭。由此，数值上知道内核地址也无法从 U 态直接读取它。
- 修改 PTE 后，CPU 可能还缓存着旧翻译。通用层用 VM 自旋锁维护各 hart 活动空间，按需本地 `sfence.vma` 和通过 SBI RFENCE 同步远端 hart。解除映射先使旧翻译失效，再回收空页表，防止另一个 hart 继续使用失效权限或已回收的地址。 [核间后端](../arch/riscv64/cpu.c) · [SMP 目标测试](../tests/smp_target.c)

可以把 [Sv39 目标测试](../tests/sv39_target.c) 当成页表实验。同一个虚拟地址在两个根页表中可指向不同物理页。写只读页、从不可执行页取指、读已经解映射的地址，分别触发对应故障。测试注册有限的预期异常恢复路径，普通未处理的内核同步异常会记录现场并停止。

### 内核堆与设备映射

[heap.c](../mm/heap.c) 的 `kmalloc/kfree` 在 Buddy 上提供字节分配。小对象使用 16 至 2048 字节的大小类，Slab 在页中划分槽位，大对象按所需大小和管理开销申请 Buddy 连续块。堆记录申请量与后端占用，[memory_stats.c](../mm/memory_stats.c) 汇总堆、物理页和 MMIO 的快照。每个分配器按自己的锁保护元数据，释放方须持有对应分配记录。

[ioremap.c](../mm/ioremap.c) 将设备物理区间按页覆盖映射到专门的内核虚拟窗口，返回地址保留原区间的页内偏移，两侧留未映射保护页。它检查范围和溢出，拒绝把 RAM 当作设备区，部分映射失败时撤销已建条目。设备驱动用 [MMIO 访问器](../include/cos/mmio.h) 访问有指定宽度和顺序的寄存器。设备物理地址、CPU 虚拟地址和设备用于 DMA 的地址各有独立含义。当前 UART 示例只有寄存器读写。 [MMIO 目标测试](../tests/sv39_target.c)

## 陷阱、中断与调度

### 一个陷阱怎样返回

陷阱包括同步异常和异步中断。执行 `ecall`、非法指令或访问不允许的页产生同步异常，定时器和 IPI 是异步中断。RISC-V CPU 记录 `sepc`（相关 PC）、`scause`（原因）、`stval`（附加信息，可用于故障地址）和先前权限等状态，然后跳转 `stvec`。通用寄存器由 [trap_entry.S](../arch/riscv64/trap_entry.S) 显式保存。入口用 `sscratch` 接入每 hart 的陷阱栈，以 trap frame 把整数现场交给 [trap.c](../arch/riscv64/trap.c)。普通恢复最终使用 `sret`。不同返回路径可以选择恢复原陷阱帧、执行调度，或者回到保存的内核续点。 [陷阱帧布局](../arch/riscv64/include/trap.h) · [RISC-V S 态规范](https://docs.riscv.org/reference/isa/priv/supervisor.html)

U 态 `ecall` 的保存 PC 加 4，恢复后从下一条指令继续。COW 的写缺页成功修复时保留故障 PC，重试原来的 store。这个差别决定了陷阱回来后是继续往下执行，还是再完成刚才失败的操作。对于用户陷阱，[arch/riscv64/user.c](../arch/riscv64/user.c) 先恢复内核空间，syscall 的可调度部分在所属线程的内核栈执行。每 hart 陷阱栈用于短时入口处理。

### 时间片、切换与多核

[arch/riscv64/timer.c](../arch/riscv64/timer.c) 读取客户机时基并经 SBI TIME 设定单次到期时间。到期后 S 态计时中断由通用 [IRQ 分派](../kernel/irq.c) 交给 [定时器核心](../kernel/timer.c)，每 hart 的定时器同时维护一个单次事件和一个调度节拍，硬件比较器设为两者中较早的截止时间。中断到来后取出已到期事件，推进下一个节拍，重设比较器后调用相应回调。板级时基 10 MHz，每 100000 次计数约为 10 ms。中断回调请求抢占，在处理完 IRQ 后进入切换路径。内核线程也可以调用 `thread_yield()` 主动请求切换。

每 hart 有 FIFO 就绪队列、当前线程和 idle 线程。一个 hart 上两个就绪线程 A、B 轮流让出 CPU 时，A 重新排到尾部，B 从头取出。 [sched.c](../kernel/sched.c) 的全局调度自旋锁串行化线程状态和队列转移。[switch.S](../arch/riscv64/switch.S) 保存被调用者保存寄存器、栈指针和返回位置。定时器打断任意指令时，完整 trap frame 先保存被打断现场，随后切换机制才处理线程栈。退出的线程先离开运行队列和自身栈，切换后由新上下文回收栈页和对象。 [轮转目标测试](../tests/sched_target.c)

主 hart 以 SBI HSM 拉起其它 hart，发布内核地址空间和各自的栈，等它们上线。平台为实际 hart ID 分配内核内部索引。远端线程入队或迁移后，可用 SBI IPI 提醒目标 hart 重调度。关本地 IRQ 只会推迟本 hart 的中断，跨 hart 的共享队列和映射还需要锁与原子操作。用户进程线程及 fork 家族当前固定到 home hart，内核线程支持跨核唤醒和主动迁移。 [平台启动](../platform/qemu-virt/boot.c) · [SMP 测试](../tests/smp_target.c)

### 等待、mutex、completion 和工作队列

等待队列把“检查条件”与“把线程标记为等待”纳入同一同步约定，避免刚检查完空队列，数据发布者已唤醒却没人登记。发布方先更新条件，再唤醒等待者。重新得到 CPU 后仍应重查条件。空闲线程可以 `wfi`，等待后续本地事件或跨核唤醒。 [等待队列测试](../tests/wait_target.c)

[同步实现](../kernel/sync.c) 的 mutex 通过 FIFO 等待者移交所有权。completion 记录通知次数，允许先发通知后等待。[工作队列](../kernel/workqueue.c) 把 IRQ 或线程提交的工作交给单个内核 worker FIFO 执行。IRQ 可以提交，可能睡眠的工作由线程执行。取消只摘除仍排队的项，正在执行的工作要通过等待清空或排空停止协调其生命周期。短时 IRQ 安全自旋锁用于共享元数据，长等待使用线程上下文。 [同步测试](../tests/sync_target.c) · [工作队列测试](../tests/workqueue_target.c)

## 用户程序与系统调用

### ELF 如何变成一个进程

[lib/elf.c](../lib/elf.c) 验证小端 RV64 静态 `ET_EXEC`、C-OS ABI note、程序头、可加载段范围与权限，以及入口是否可执行。[process_vm.c](../kernel/process_vm.c) 建立新页表，为加载段申请页框、复制 ELF 字节、清零段中剩余空间，并设置用户权限。代码段不可写。用户栈四页，外侧保留保护页，整个初始映像受页数上限约束。失败时销毁这份未提交的映像并释放页引用。

初始 `sp` 对齐到 16 字节，栈上顺次布置 `argc`、带空终止的 `argv` 和 `envp` 指针数组，以及 `AT_NULL`。 [crt0.S](../user/rv64/crt0.S) 从这里加载参数、调用 `main`，把它的返回值作为 `exit` 参数。内核为启动的进程打开 `/dev/console` 得到 0、1、2；平台等 init 成功后再独立调用 `process_run` 启动 Shell。init 只负责完成自身初始化工作，可直接看它如何创建 `/tmp` 和输出一行消息。 [原生 ABI](ABI.md) · [init.c](../user/init.c)

### 从 C 的 write 到硬件寄存器

以 Shell 调用 `write(1, text, length)` 为例，`1` 是该进程打开的标准输出描述符。

1. [用户 libc](../user/libc.c) 调用 [RV64 syscall 包装](../user/rv64/syscall.h)，令 `a7=COS_SYS_WRITE`，把 fd、缓冲区虚拟地址和长度置于 `a0–a2`，然后执行 `ecall`。ABI 最多使用 `a0–a5` 六个参数寄存器。
2. 陷阱路径保存用户寄存器，切回内核地址空间，按完整的 `a7` 查 [只读系统调用表](../kernel/process.c)，未登记的编号返回 `-COS_ENOSYS`。普通结果存入 `a0`，其余通用寄存器保留。
3. [process_io.c](../kernel/process_io.c) 持有打开文件的临时引用，检查长度上限和用户地址的整个区间。内核逐页检查用户范围、页和权限，再将数据复制到内核缓冲区。即使仅第二页不可访问，`write` 也在提交文件写入前返回 `-COS_EFAULT`。读取则先验证输出区，再读入内核缓冲区并 copyout。
4. VFS 调用对应文件操作。对 fd 1，路径是 devfs → TTY → UART；若用 `open` 打开的是 tmpfs 文件，则进入 tmpfs 的内存数据写入实现。结束后释放临时引用。
5. 返回 U 态后，libc 将 ABI 的负错误码转换成用户接口的失败值和 `errno`。本项目通过 `cos_errno_location()` 取得线程对应的 errno 存放位置。 [用户态回归](../tests/user_fixture.c)

### fork、exec、回收、映射和线程

| 机制 | 内部实现 | 可观察例子 |
| --- | --- | --- |
| `fork` 与 COW | 创建子进程及独立页表，克隆描述符表和 cwd 引用。可写页在父子两边先改成只读，底层页框由引用计数共享。首次写触发缺页，若仍共享则复制整页并替换映射，若只有一份引用则恢复写权限。内核 copyout 写入同一类页时也走 COW。 | fork 后子进程修改变量，父进程仍读到旧值。测试另用 syscall 向子进程用户缓冲区写入，覆盖 copyout 路径。 |
| `execve` | 复制并检查路径、参数和环境向量，经 VFS 读取 ELF，在独立根页表中准备新映像。全部成功才替换旧映像和寄存器上下文，保留 PID、cwd 与打开的描述符。失败时原程序可以继续处理错误。 | Shell 的 `/bin/echo hello` 在 fork 出来的子进程执行新 ELF，输出仍经原控制台描述符。 |
| `waitpid` | 子进程结束时释放自身资源并发布退出记录，父进程读取可选状态并回收记录。父进程先退出时也有孤儿清理路径。 | Shell 等前台子命令退出后才继续显示提示符。用例检查 PID、状态和无可回收子进程时的返回。 |
| `mmap/munmap` | 从用户范围选空闲虚拟页，当前实现实际分配页，匿名映射清零；私有文件映射按指定偏移创建快照，保留文件原打开偏移。解除映射撤销 PTE 并放回页引用。 | 私有文件映射中的写入不会更新 tmpfs 文件；用例检查映射前后文件与内存内容。 |
| 信号 | 进程记录 pending，回用户态前选可交付信号。默认动作可终止线程组，自定义动作暂存当前用户上下文，设置 handler 的 PC、参数和返回跳板，由 `sigreturn` 恢复。等待路径会检查中断条件。 | 自定义 SIGTERM 处理在返回边界被执行，等待可报告 `EINTR`；未恢复的用户故障由进程退出路径记录。 |
| 用户线程 | 每个用户线程由内核执行流承载，拥有独立用户栈、上下文、TID 和 errno，线程组共享映像、cwd 和描述符表。进程相关的闭锁与本地 IRQ 约束依赖 home hart。 | 两个线程可以交换共享变量，`thread_join` 收集线程结束结果；线程组退出时其它线程也结束。 |

当前 `fork` 和 `execve` 要求主线程调用且无其它运行中的线程，`mmap` 提供私有匿名和普通文件快照，信号与 libc 都是当前原生 ABI 的子集。Linux 可执行文件需要不同的 syscall ABI 和运行环境。 [进程实现](../kernel/process.c) · [进程 VM](../kernel/process_vm.c) · [ABI 限制](ABI.md) · [用户态测试](../tests/user_target.c)

## 文件系统、设备与串口

### VFS 统一了什么

[VFS](../fs/vfs.c) 提供同一套路径解析、挂载、引用和打开文件操作，后端用操作表接入。根挂载是 [tmpfs](../fs/tmpfs.c)，目录和文件数据在内核 RAM。特殊的 [devfs](../fs/devfs.c) 挂载到 `/dev`，节点把操作转发给设备回调。文件树和位置的基本对象如下。

| 对象 | 保存的信息及生命周期 |
| --- | --- |
| `superblock` | 一份文件系统实例和后端操作表，由挂载与所属 inode 持引用。 |
| `inode`、`dentry` | inode 承载类型和后端数据，dentry 把路径分量连接到 inode。目录树、打开文件、挂载按约定持有引用。 |
| `mount` | 将一个子文件系统的根接到父树路径上。打开文件及子挂载持引用，所以忙挂载不能立即卸载。 |
| `file` | 一次打开实例，保存打开标志、偏移和目录游标。再次 open 通常有另一个偏移，fork 继承的 fd 引用同一个打开实例。 |
| `fd_table` | 进程的整数索引表，最多 32 个槽位。open 和 pipe 先预留槽位再公布文件对象，失败时撤销预留。fd 查找持临时引用，close 把槽位清除后释放引用。 |

例如从 `/dev` 解析 `..` 时要跨回父挂载，普通目录中的 `..` 则走父目录链接。相对路径从进程 cwd 开始。unlink 摘掉名字后，已经打开的 `file` 仍持 dentry 和挂载引用，原数据可以读到最后一个文件引用关闭。VFS 用命名空间自旋锁保护路径树和挂载拓扑，文件锁保护偏移，后台锁保护 inode 数据或设备状态。`fd_table` 锁只保护槽位，实际 I/O 在释放表锁后执行。 [VFS 所有权与锁序](VFS.md) · [VFS 目标测试](../tests/vfs_target.c)

[匿名 pipe](../fs/pipe.c) 返回两个文件端点和两个 fd，底层是共享的 4096 字节环形缓冲。空而仍有写者时 read 返回 `EAGAIN`，写端全部关闭且数据已读完时为 EOF，读端关闭后写返回 `EPIPE`。`poll` 查询各 file 的就绪状态，必要时在锁外让出 CPU 或等中断，醒来重查。当前串口输入采用轮询，因此空闲时也可以靠定时节拍再检查。 [文件 syscall](../kernel/process_io.c) · [VFS 语义](VFS.md)

### 设备从注册到解绑

[设备核心](../drivers/core.c) 用 bus 组织可匹配的 device 和 driver，用 class 支持按类与名称查找。平台注册 `uart0`，兼容标识为 `ns16550a`，携带一段物理 MMIO 资源。设备和驱动谁先登记都可以在另一方加入后触发匹配。匹配后 `probe` 获取资源并发布驱动状态。探测失败先回收本次资源，暂缺依赖可登记为延迟探测并由线程重试。

[resource.c](../drivers/resource.c) 的托管资源在获取成功、登记后交给设备核心管理。回滚或解绑时按逆序释放。UART 的 `probe` 使用设备资源与 `devres_ioremap`，`remove` 在端口锁内清空运行时映射指针，使后来访问看到离线。正在持该锁的访问先完成，设备核心随后再解除映射。拓扑 mutex 串行化绑定、解绑和同步通知，查找用独立的自旋锁持有引用。设备引用延长对象和不可变元数据的寿命，活跃 I/O 仍由驱动同步。 [资源实现](../drivers/resource.c) · [16550 驱动](../drivers/uart16550.c) · [回调约束](DRIVERS.md)

启用完整驱动前，早期控制台用固定 MMIO 打印启动日志。运行时控制台与早期日志共用端口锁，普通 I/O 通过托管映射执行。测试镜像先绑定再解绑 UART，检查 MMIO 映射统计恢复，然后重新绑定给后续 VFS 和 Shell 路径使用。 [平台 UART](../platform/qemu-virt/early_uart.c) · [设备目标测试](../tests/device_target.c)

### 按键怎样变成命令

```text
宿主终端按键 → QEMU 串口输入 → 16550 RX 状态与数据寄存器
  → 轮询驱动 → TTY 输入环 → devfs 文件操作 → poll/read syscall
  → 用户态 line_edit.c → shell.c 解析并执行命令
```

[TTY](../drivers/tty.c) 在 read 或 poll 中从 UART 填充 512 字节输入环，保存原字节，包括方向键产生的 ANSI 序列。输出时把裸 LF 转成 CRLF，短写截在 CR 和 LF 中间时留待下一次补发。TTY 传输回调在 IRQ 安全锁内有界运行，VFS 文件锁、TTY 锁、UART 端口锁按此顺序获取。字符回显、历史和光标编辑由 [line_edit.c](../user/line_edit.c) 完成。两个控制台节点 `/dev/console` 与 `/dev/ttyS0` 共享 TTY 输入。 [TTY 实现说明](TTY.md)

可在 `make run` 的提示符下输入这些命令，观察不同后端和进程行为。

```text
pwd
cd /tmp
write demo.txt hello from C-OS
ls
cat demo.txt
/bin/echo external program
man shell
cd -
```

`cd /tmp` 改的是 Shell 自己的 cwd，之后 `write` 在 tmpfs 创建或改写文件，`cat` 从 tmpfs 读出数据再写往控制台。显式 `/bin/echo` 避免命中同名内建命令，可观察 fork、exec 和 wait 的前台路径。`man` 同样是外部程序。重启客户机后 tmpfs 内容随原 RAM 文件系统消失。 [Shell 源码](../user/shell.c) · [交互回归](../tests/shell.py)

## 头文件查找与符号跳转

### 双引号和尖括号

对本项目使用的 Clang，普通本地 `#include "x.h"` 先查写出该指令的文件所在目录。如果有 `-iquote`，接下来查这些仅用于双引号的路径，再继续公共搜索路径。`#include <x.h>` 从公共搜索路径开始，按顺序查 `-I`、系统头目录等。搜索发生在预处理阶段，找到后按当前宏定义和包含上下文处理头文件。下面同一个项目同时使用两种写法。 [预处理器搜索路径](https://gcc.gnu.org/onlinedocs/cpp/Search-Path.html) · [Clang 系统头文件说明](https://clangd.llvm.org/guides/system-headers)

| 实例 | 怎样找到 |
| --- | --- |
| [shell.c](../user/shell.c) 的 `"line_edit.h"` | 与引用它的源码同在 `user/`，双引号先查该目录。 |
| [libc.c](../user/libc.c) 的 `"syscall.h"` | 经 `-Iuser/rv64` 找到汇编 syscall 包装。 |
| [init.c](../user/init.c) 的 `<coslib.h>` | 经 `-Iuser/include` 找到项目的用户 libc 声明。 |
| [coslib.h](../user/include/coslib.h) 的 `<cos/fs.h>`、`<cos/process.h>` | 经 `-Iinclude/uapi` 找到公开头，查找内容是头名前缀拼接后的具体路径。 |
| [kernel/main.c](../kernel/main.c) 的 `<cos/kernel.h>` | 经 `-Iinclude` 找到内核头。内核同样可用这个根目录包含 `<uapi/cos/syscall.h>`。 |
| `<stddef.h>`、`<stdint.h>` | 通常来自 Clang 的资源头目录，具体以当前目标和编译器搜索输出为准。 |

因此代码用双引号常是在表达局部依赖，用尖括号常是在表达从某个配置好的接口根目录导入。角括号是否找到项目内文件，取决于搜索参数；头文件写法也不会决定由哪个 `.c` 提供函数体。比如 `<coslib.h>` 提供 `write` 的声明，`user/libc.c` 提供函数体，链接器随后解析符号。

### VS Code 为什么能跳转

VS Code 中的 clangd 扩展把当前编辑内容经语言服务器协议交给 clangd，clangd 读取每个翻译单元的编译命令，以目标 ISA、语言模式、宏和头搜索路径复现预处理、语法和类型分析。它在当前翻译单元建立语法树，在项目范围维护可查询的符号索引。当你在 `#include` 路径上执行“转到定义”时，扩展可定位预处理器解析出的文件。当你在 `write`、`COS_SYS_WRITE` 或结构体名上执行跳转时，clangd 用语义信息和索引定位其声明、定义或宏位置。跨文件结果取决于相应翻译单元是否被分析和索引。 [clangd 编译命令设计](https://clangd.llvm.org/design/compile-commands) · [clangd 功能说明](https://clangd.llvm.org/features)

`compile_commands.json` 中每条记录包含源文件 `file`、工作目录 `directory` 和 `arguments` 或 `command`。相对 `-I` 路径从该工作目录解析。clangd 会为缺项来源推断命令，独立打开的 `.h` 也通常借用已知包含它的源文件命令，或按相似文件名推断。因而同一个头从用户 `.c` 跳入和直接从文件树点开，可能看到不同诊断。 [编译数据库格式](https://clang.llvm.org/docs/JSONCompilationDatabase.html) · [clangd 命令推断](https://clangd.llvm.org/design/compile-commands)

## VS Code 红线的根因与修正

### 本仓库复现出的原因

[Makefile](../Makefile) 的 `COMPILE_FRAGMENTS := $(OBJECTS:.o=.json)` 仅列出普通内核对象的命令片段。内核 C 和 `.S` 规则调用 Clang 的 `-MJ` 生成片段，[合并脚本](../tools/compile_commands.py) 将它们汇总到根目录。用户态编译规则有独立的 `USER_INCLUDES` 和 `USER_CFLAGS`，但未生成相应片段，也没有参与合并。因此 `make` 可以构建用户 ELF，同时生成一份缺少用户文件命令的数据库。

本次实测根目录数据库有 **43 条记录，`user/` 下为 0 条**。clangd 22.1.8 对 `kernel/main.c` 使用数据库记录，报告 0 个错误。检查 `user/init.c` 时，日志显示 `Compile command inferred from arch/riscv64/context.c`。借来的命令只有 `-Iinclude -Iarch/riscv64/include`，找不到 `coslib.h`，后面才产生 `NULL`、`errno`、`mkdir` 等级联错误。对 `user/shell.c`、`user/line_edit.c` 的检查也复现了包含链上的 `cos/fs.h` 缺失。用户机器的 VS Code 当前扩展状态需要从自身输出日志识别。

另一个细节是两个不同的 `cos/process.h`。若只在借来的内核参数后追加 `-Iinclude/uapi`，`<cos/process.h>` 仍会优先选到 `include/cos/process.h`。本次也复现了这种情况，Shell 随后报告 `COS_WIFEXITED` 与 `COS_WEXITSTATUS` 未声明。真实用户编译只使用下面第二行的三个头目录，`lib/memory.c` 的用户复用对象另有专用的 `-Iinclude` 规则。

```text
内核源码                   -Iinclude -Iarch/riscv64/include
一般用户源码与用户夹具      -Iinclude/uapi -Iuser/rv64 -Iuser/include
```

### 先分清编译失败和编辑器诊断

在与 VS Code 工作区相同的环境中打开仓库根目录，尤其是 Remote SSH、WSL 或 Dev Container 场景。数据库的生成目录与使用它的编辑器进程需要指向同一份文件。将仓库移动到其它路径后，应在新目录重新生成编译命令片段和数据库，检查 `directory` 是否仍是旧路径。

```sh
make
clangd --check=kernel/main.c
clangd --check=user/init.c
clangd --check=user/shell.c
```

- `make` 出错时，从第一条编译或链接错误查起。若要确认本次确实重新解析了某个用户文件，可用 `make -B build/user/shell.o` 单独编译该文件。查看真实命令时用 `make -nB build/user/shell.o`。
- `make` 成功而编辑器报错时，看 VS Code 的 **输出** 面板，选择 **clangd**，核对实际命令、它来自数据库还是 inferred/fallback、目标参数和三个用户头目录。路径存在但宏缺失时，可从该宏跳到头文件，检查是否解析了另一份同名头。
- 若错的是 `<stdint.h>` 等工具链头，核对 clangd 可用的 Clang 资源目录和目标环境。可以运行 `clang -print-resource-dir`，或用 `clang --target=riscv64-unknown-elf -ffreestanding -E -v -x c /dev/null` 查看搜索表。使用交叉编译器驱动来提供工具链路径时，按 clangd 文档核对是否需要 `--query-driver`。 [clangd 排查指南](https://clangd.llvm.org/troubleshooting) · [系统头配置](https://clangd.llvm.org/guides/system-headers)
- 如果红线来自 Microsoft C/C++ 的 IntelliSense，查看其 **C/C++: Log Diagnostics**、`compileCommands`、`compilerPath` 和头路径。数据库中没有匹配源文件时，该扩展会使用自己的基础配置。clangd 的 `.clangd` 由 clangd 读取。两套分析器同时给 C 文件标诊断时，使用 VS Code 的工作区扩展设置可只启用你正在排查的一套。 [VS Code C/C++ 配置参考](https://code.visualstudio.com/docs/cpp/customize-cpp-settings)

### clangd 的局部配置示例

先运行 `make`，保证可推断的命令包含 RV64、C17 和 freestanding 参数，然后可在仓库根目录新建或合并以下 `.clangd` 配置。规则仅匹配用户 C、用户头及用户态测试夹具。它先移除推断命令的 `-I` 及其参数，再按真实用户编译顺序添加三个目录，从而处理同名头冲突。

```yaml
If:
  PathMatch: (user/.*\.(c|h)|tests/user_fixture\.c)
CompileFlags:
  Remove: [-I]
  Add: [-Iinclude/uapi, -Iuser/rv64, -Iuser/include]
```

配置后再看 `clangd --enable-config --check=user/shell.c` 的实际命令和解析诊断。这里仍可能显示 *inferred from*，它说明基础命令来自推断，`-I` 应已替换为用户目录。本次在临时副本中验证了这段配置。六个普通用户 C 文件和用户夹具的头文件、未声明标识符等解析报错消失。clangd 22.1.8 的 `--check` 对 `shell.c` 仍有 `SwapBinaryOperands` 重构检查条目，单独检查 `user/rv64/syscall.h` 时仍有 `DefineOutline` 条目，这些条目来自 `--check` 演练代码动作。本次没有操作实际 VS Code 窗口。 [clangd 配置语法](https://clangd.llvm.org/config)

更长期的做法是让构建系统直接导出每个用户翻译单元的实际命令。每个用户 C 编译规则应同时声明 `.o`、`.json` 输出，使用它本来就有的 `USER_INCLUDES` 和 `USER_CFLAGS` 加上 `-MJ`，然后把用户片段加入 `compile_commands.json` 的依赖和合并输入。`user/rv64/crt0.S`、`tests/user_fixture.c`、复用的 `lib/memory.c` 等特殊规则各按实际参数登记。若数据库包含 `lib/memory.c` 的多个角色，同一个文件可以有多条记录，诊断时要确认编辑器选中的角色。生成文件在 `.gitignore` 中，所以要改变生成规则才能在重建后保留覆盖范围。本文提供配置示例，仓库的 Makefile 和工作区编辑器配置未应用这些改动。

## 阅读与验证索引

| 想观察的机制 | 从哪里开始 |
| --- | --- |
| 固件交接、内核入口地址、段权限 | `llvm-readelf -h -l build/kernel.elf`、`make debug`、[kernel.ld](../platform/qemu-virt/kernel.ld) |
| 内存分配、保护页、页权限 | `make test` 的 `MEM:PAGES`、`VM:SV39`、`MM:SERVICES` 与 [内存测试说明](TESTING.md) |
| 抢占、等待和同步 | `SCHED:PREEMPT`、`SCHED:WAIT`、`SCHED:SYNC`、`SCHED:WORKQUEUE`，对照 [调度源码](../kernel/sched.c) |
| 多 hart、远端 TLB、迁移 | `make test-smp` 的 `SMP:PASS`、[跨核用例](../tests/smp_target.c) |
| COW、映射、信号、线程 | `USER:FORK-EXEC-COW`、`USER:MMAP`、`USER:SIGNAL`、`USER:THREAD`，对照 [用户夹具](../tests/user_fixture.c) |
| 文件、TTY、设备生命周期 | `VFS:PASS`、`DEVICE:TTY`、`DEVICE:PASS`、`DEVICE:UART` 和 [串口测试](../tests/shell.py) |
| VS Code 用户路径和 ABI 头 | `clangd --check=user/init.c`、`clangd --check=user/shell.c` 和 [Makefile](../Makefile) 的用户编译规则 |

本文编写时，在隔离副本中用 Clang/LLD 22.1.8、QEMU 10.2.2、OpenSBI 1.7 实际运行了 `make -j4 test` 和 `make -j4 test-smp`。两次使用 128 MiB，分别为 1 和 4 hart，主机单测、QEMU 启动和普通镜像的串口 Shell 回归均通过。另外用串口运行了本文的 Shell 示例，确认文件写入和读取、外部程序、man 和目录切换的结果，并用 `llvm-readelf` 检查了内核与 Shell 的 ELF 入口及装载段。本次未连接实板或运行上述 GDB 交互示例。
