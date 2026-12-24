# 当前状态

## 启动与物理内存

| 项目 | 状态 |
| --- | --- |
| V01-01 构建与目标配置 | GNU Make 使用 Clang 交叉编译 RV64 C17/汇编，使用 LLD 链接。生成 ELF 和 clangd 编译数据库。 |
| V01-02 固件入口和诊断 | QEMU virt 经 OpenSBI 将单 hart 交给 `0x80200000` 的 S 态入口。已实现静态启动栈、BSS 清零、C 入口、致命陷阱入口、早期轮询 UART 和最小 SBI。 |
| v0.2 物理内存第一阶段 | 已从 FDT 获取 RAM 与保留区，并接通 boot allocator、页描述符和 4 KiB 单页分配。覆盖路线图 V01-03 的内存清单部分和 V01-04。 |
| v0.2 Buddy 分配器 | 物理页池支持 0 至 18 阶连续块，单页接口继续使用 0 阶。分裂和合并遵守 FDT 保留区、物理空洞及描述符存储边界。 |
| 通用地址空间与 Sv39 | 启动启用三级页表。通用 API 支持空间创建、切换、非活动空间销毁，以及 4 KiB 单页映射、解除映射、权限变更与查询。 |
| 内核内存服务 | Slab 和 Buddy 后端提供 `kmalloc/kfree`。支持内核 `ioremap/iounmap`、栈及 MMIO 保护页和内存使用快照。 |
| v0.3 调度 | 单 hart 内核任务与线程、RV64 上下文切换、主动让出与 10 ms 定时器抢占、FIFO 等待队列、线程及 IRQ 唤醒、切换后回收退出线程。 |
| v0.3 同步和 Workqueue | FIFO 交接 mutex、计数型 completion、单 worker FIFO Workqueue，支持 IRQ 提交、取消排队项、等待清空和排空停止。 |
| v0.4 用户态第一阶段 | RV64 原生静态 ELF、独立 Sv39 页表与带保护页的用户栈、U 态异常隔离，以及 `write`、`exit`、`getpid`、`yield`。普通镜像运行内置 `init.elf`。 |
| v0.5 VFS 与基础用户空间 | tmpfs、挂载、目录、路径和描述符 I/O，devfs 控制台、匿名 pipe、poll、最小 libc、init 和用户态 shell。 |
| RV64 进程扩展 | `fork/execve/waitpid`、COW、匿名及文件私有映射、基础信号、用户线程、进程工作目录和 shell 外部程序。 |
| v0.6 设备驱动核心 | 总线、设备、驱动、设备类、引用、延迟探测、同步事件及托管回收。QEMU virt 的轮询 UART 已通过资源驱动接入 devfs。详见 [设备驱动设计](DRIVERS.md)。 |
| 串口 TTY | 共享终端设备、环形输入队列、输出 CRLF、ANSI 行编辑和组合键、会话历史及独立的 man。详见 [TTY](TTY.md)。 |
| v0.6 RV64 SMP | QEMU virt 启动 1–8 hart。每 hart 有独立运行队列、空闲线程、陷阱栈和定时器。支持跨核唤醒、主动迁移、跨核同步，以及页表回收前的同步 TLB shootdown。 |
| V01-06 陷阱、IRQ 和时间核心 | RV64 完整整数 Trap Frame、可恢复同步异常、`ecall` 分类、通用 IRQ 表和 SBI TIME 单次事件。 |
| 启动测试 | 已有主机单元测试和 QEMU 启动、陷阱及定时中断测试。完整 v0.1 集成回归与 CI 仍属于 V01-08。 |
| 已验证工具链 | Clang/LLD 22.1.8、GNU Make 4.4.1、QEMU 10.2.2、OpenSBI 1.7。 |

## 已执行验证

- Shell 的工作目录提示符、长路径缩写、`cd -`、`clear` 与错误信息通过单 hart、四 hart 和八 hart／256 MiB 串口回归。测试验证切换失败时提示符和上一个目录保持正确。
- TTY 和 Shell 通过单 hart、四 hart 和八 hart／256 MiB 启动及真实串口回归，覆盖输入绕回、挂断、短写补发 LF、组合键、历史、man 和原有文件命令。

- v0.6 设备核心通过 `make test`、`make test-smp` 和八 hart／256 MiB 回归。`DEVICE:PASS` 覆盖两种注册顺序、重复注册、失败和延迟探测、取消、解绑通知、引用存活和逆序回收。`DEVICE:UART` 验证 UART 注销恢复 MMIO 统计。串口 Shell 验证重新绑定后的控制台读写。
- 系统调用改用按 ABI 编号索引的只读分派表。`make test` 和 `make test-smp` 均通过，覆盖未分配编号、超出表范围的编号，以及低 32 位与已注册调用相同的非法编号。

- `make test` 和 `make test QEMU_MEMORY=256M` 均通过。主机用例覆盖 Buddy 分裂、合并和碎片。单 hart 虚拟机通过连续页、全页池分配和回收、非法指令、预期断点和定时器检查后，以状态 0 关机。
- 128 MiB QEMU 补加 32 KiB FDT 静态保留区后，空闲页数减少 8 页，启动回归仍通过。
- Sv39 主机测试覆盖重复映射、非规范地址、页表分配失败回滚和空页表回收。QEMU 捕获预期的写入、取指和解除映射后读页故障，并验证同一虚拟地址重新映射到不同物理页。
- QEMU 在同一 hart 的两个根页表之间切换，验证同一虚拟地址的物理页与写权限随空间切换，以及修改非活动空间后再次切入时的权限和缺页结果。销毁非活动空间后，空闲页计数恢复。
- 内存服务测试覆盖 Slab 复用、堆耗尽、MMIO 跨页映射失败回滚。QEMU 通过临时映射读取 UART，验证两套栈、MMIO 两侧的保护页和解除映射后的地址均触发预期缺页，回收后统计恢复。
- QEMU 在 128 MiB 和 256 MiB 下运行两轮三线程测试，验证 FIFO 轮转、显式退出、入口自然返回、被调用者保存寄存器和 IRQ 状态。全部退出后只剩启动线程，页池和堆计数恢复。
- 128 MiB 和 256 MiB 的 `make test` 均通过 `SCHED:PREEMPT`。启动线程和两个工作线程通过定时器中断切换，验证陷阱帧恢复、屏蔽 IRQ 时延后抢占、单次事件交付及线程栈回收。
- 128 MiB 和 256 MiB 的 `make test` 均通过 `SCHED:WAIT`，验证 FIFO 等待、条件先发布、唤醒后重查条件、定时器 IRQ 唤醒，以及线程退出后恢复内存计数。
- 128 MiB 和 256 MiB 的 `make test` 均通过 `SCHED:SYNC` 和 `SCHED:WORKQUEUE`，验证 mutex 交接、completion 通知、IRQ 提交、并发等待清空、排空停止和 worker 资源回收。
- QEMU 在 128 MiB 和 256 MiB 下验证 1、2、4、8 hart，覆盖 32 次重复启动。多 hart 用例验证两个方向的迁移、远端批量唤醒、跨核锁和页回收，以及权限收紧、解除映射和重映射后的远端 TLB 状态。普通四 hart 镜像到达 `BOOT:PASS` 后保持运行。
- 用户态回归在 1、4、8 hart 配置通过正常 ELF、坏指针、U 态内核访存隔离、非法指令恢复和抢占检查。普通单核和四核镜像实际运行内置 init，替换成故意执行非法指令的 init 时也继续到达 `BOOT:PASS`。
- `make test`、`make test-smp` 和八 hart 的 256 MiB 配置通过 VFS、管道、poll 和普通镜像 shell 的串口回归。1、4、8 hart 下另外完成 12 次启动回归和 12 次 shell 会话。
- 1、4、8 hart 回归覆盖 fork 的用户写和 copyout COW、失败 exec 回退、成功 exec 的 PID 与 FD 继承、孤儿回收、匿名与文件 mmap、SIGTERM 中断等待、线程回收和线程组退出。普通镜像串口回归覆盖 `cd/pwd`、相对路径和 `/bin/echo`。两种内存配置下另外完成 12 次启动回归和 12 次 shell 会话。
- `make run` 确认普通镜像打印通过标记，继续等待直至主机终止 QEMU。
- 让 QEMU 以 `-S` 保持暂停，启动脚本在 1 秒后返回 124。
- LLVM 工具确认产物为小端 RISC-V ELF64，可加载段权限分离、入口为 `0x80200000`，无动态解释器和未定义符号。clangd 从生成的数据库检查 `kernel/main.c`，报告 0 个错误。
- 通过 GDB 在 `_start` 向 BSS 探针写入非零值。进入平台 C 入口时探针为零，`sp` 位于 16 字节对齐的栈顶，固件入参保持不变。断点异常进入致命陷阱处理，`scause=3`。
- 当前完整向量另经 GDB 注入未注册的断点，验证致命分支记录 `scause=3` 及触发指令的 `sepc`。

## 待办

- [x] V01-01 构建与目标配置。
- [x] V01-02 固件入口和诊断。
- [ ] V01-03 硬件描述与引导清单。内存范围已接通，CPU、UART 与 PLIC 资源仍待解析。
- [x] V01-04 物理页分配。
- [x] V01-05 Sv39 与通用 VM。已验证地址空间切换、4 KiB 页和 RV64 跨核 TLB 失效。
- [x] V01-06 陷阱、IRQ 和时间核心。
- [ ] V01-07 设备资源与最小驱动。
- [ ] V01-08 集成、启动回归与 CI。

外部中断控制器、其余 DTB 资源解析和用户态地址空间按 [任务表](ROADMAP.md#v01-任务及验收条件) 推进。
