# RV64 开发镜像

在仓库根目录运行 `make -j4 dev`，得到 `build/dev/kernel.elf`。`make run-dev` 用 QEMU virt 启动它，`make test-dev` 运行串口回归。普通镜像保留自己的构建目录、容量和启动文件。开发镜像使用同一个 C-OS ABI v1 和 ELF 装载器。

## 在系统内开发

在 Shell 执行以下命令。`/examples/hello.c` 可直接打开修改，`/tmp` 可用于存放自己的源码和输出。

```sh
cd /tmp
cc /examples/hello.c -o hello
./hello world
vim demo.c
```

Vim 按 `i` 进入插入模式。按 Esc 后输入 `:wq` 并回车保存退出，`:q!` 放弃修改。退出编辑器后运行 `cc demo.c -o demo` 和 `./demo`。使用 `cc main.c helper.c` 可将多个翻译单元链接成默认文件 `a.out`，然后运行 `./a.out`。Shell 按空格分隔参数，程序名不含斜杠时会去 `/bin` 查找。

- `/bin/vim` 是 Vim 9.1 Tiny，使用内置 xterm 控制序列和 80×24 串口。当前支持普通编辑、搜索和替换。没有语法高亮、插件运行时、交换文件或备份。请在 Shell 中调用编译器，Vim 的外部命令和作业控制尚未接通。
- `/bin/cc` 通过 libtcc 在用户进程中预处理、编译和静态链接整数 C 程序。`cc -v` 显示版本。支持 `.c` 输入和 `-o` 输出，默认查找 `/include` 下的系统头文件。暂不支持浮点类型、动态链接、独立编译选项或完整的 C 标准库。当前接口面向小型程序。
- `/lib/crt.o` 包含原生启动入口、版本 note、项目用户库、内存例程以及 [runtime.c](runtime.c)。可用声明见 [include/](include/)。`printf` 支持 `%%`、`%c`、`%s`、`%d`、`%i`、`%u`、`%x` 和整数的 `l`、`z` 长度修饰符。`malloc` 每次独占一段私有匿名映射，`free` 释放对应映射。`read` 和 `write` 单次最多 4096 字节。
- 所有文件位于 tmpfs，重启后丢失。保存和链接直接写目标文件。编译或符号解析失败时保留原程序，写入失败时删除不完整的输出。当前缺少原子重命名，重要内容请另行保留。默认串口下 Ctrl+C 会退出 QEMU。

## 构建和来源

首次构建需要主机的 Clang、LLD、llvm-ar、llvm-ranlib、GNU Make、Python 3、curl、tar、gzip、xz、patch 和常用 Unix 构建工具。主机只负责准备开发镜像。进入 C-OS 之后，编辑、编译和执行都在虚拟机中完成，无需主机目录共享。

[prepare.py](prepare.py) 记录下载地址和 SHA-256。离线构建时将下表对应的原始压缩包放入 `build/ports/dist/`，保持文件名和字节内容一致。每次构建都校验缓存，校验失败会停止。通过后才会解包到 `build/ports/src/`。配置和补丁变更会重新生成对应源码树，修改请保存在仓库的 `ports/` 目录。

| 缓存文件 | 上游版本 | 使用范围及许可文件 |
| --- | --- | --- |
| `vim.tar.gz` | [Vim v9.1.0000](https://github.com/vim/vim/tree/v9.1.0000) | 使用原始源码、[Tiny 配置](vim_config.h)和本地入口。见 `vim/LICENSE`。 |
| `tcc.tar.gz` | [TinyCC f2486b0](https://github.com/TinyCC/tinycc/tree/f2486b0e42e03cbd5d73e0f1ead1b7ec629dfe8b) | libtcc 与 RV64 后端。见 `tcc/COPYING` 中的 LGPL 2.1 和各文件声明。 |
| `musl.tar.gz` | [musl 1.2.5 镜像](https://github.com/ifduyue/musl/tree/v1.2.5) | 两个工具私有的静态 libc，见 `musl/COPYRIGHT` 中的 MIT 许可和各文件例外。 |
| `rt.tar.xz` | [LLVM compiler-rt 19.1.7](https://github.com/llvm/llvm-project/releases/tag/llvmorg-19.1.7) | 两个工具使用的软件浮点及整数辅助函数，见 `rt/LICENSE.TXT` 中的 Apache 2.0 和 LLVM 例外。 |

构建过程在 `build/ports/licenses/` 保留上述四份原文，`build/ports/obj/` 保留可重新链接的目标文件。仓库提供配置、适配层和补丁。分发生成的镜像时还需按对应许可处理源码、修改说明、声明与重新链接材料。

## 执行边界

- [rv64/syscall_arch.h](rv64/syscall_arch.h) 将 musl 内部请求交给[用户态适配层](rv64/syscalls.c)。原生系统调用通过 `user/rv64/syscall.h` 发出。两个工具各自使用单线程，描述符表和终端设置随进程创建和销毁。每个打开的槽位独占一个原生描述符，定位成功后才替换旧描述符。未实现的调用返回 `ENOSYS`。
- 原生 ABI 缺少 `stat` 和 `lseek`，适配层用独立打开的顺序读游标测量文件长度和定位，成本随偏移增加。路径标识和时间戳为合成值，只适合路径稳定、没有并发修改的普通文件。控制台按原始字节传输，时间来自 virt 的 TIME 计数器。musl 堆元数据使用可读写匿名映射，当前没有 `mprotect`。
- [TinyCC 补丁](rv64/tcc.patch) 将装载段边界和偏移对齐到页，使用 LP64 整数标志，省去动态重定位保护段和硬浮点属性，拒绝浮点类型及常量，检查输出错误。启动对象提供 `_start` 和 `.note.cos`。Shell 通过普通 `fork/execve/waitpid` 运行产物，装载器继续检查原生 note、段范围及写执行互斥。
- 开发镜像允许每个文件最大 2 MiB、每进程 2048 个用户页，其中栈占 64 页。执行小程序时先申请 64 KiB 缓冲区。若读满，从文件开头重新读取完整快照，确保装载的内容来自同一次加锁读取。
