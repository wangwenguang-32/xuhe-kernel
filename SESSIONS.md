# 序核开发会话导航

所有会话共用 `xuhe-kernel` 目录。选一行，在对应会话中发送该行的开场语即可。需要切换模块时保留当前工作区，避免两个会话同时修改同一个文件。

本机若有 `docs/Open-Codex.cmd`，可双击它选择会话，或查看 `docs/CODEX-SESSIONS.local.md` 中的恢复命令。这两份文件包含本机专用的会话映射，由 Git 忽略。在其他机器上可按下表重新建会话。

## 按模块开始

| 会话名 | 阅读入口 | 可直接复制的开场语 |
|---|---|---|
| 00 - Kernel Architecture | [项目概览](README.md) · [启动入口](init/main.c) | 从 init/main.c 画出内存、驱动、根文件系统和首个任务的初始化顺序，指出依赖关系。先讲解，不改代码。 |
| 01 - Device Core | [设备核心](drivers/core/README.md) | 从 device_register() 和 driver_register() 分别追踪两种注册顺序，解释 probe 为什么能安全发布子设备。先讲解，不改代码。 |
| 02 - VFS | [VFS](fs/vfs/README.md) · [DevFS](fs/devfs/README.md) | 以打开、读取和关闭 /dev/zero 为例，追踪 VFS、DevFS 和字符接口的引用变化。先讲解，不改代码。 |
| 03 - Memory Management | [内存管理](mm/README.md) | 从 memory_init() 梳理初始化顺序，再跟踪一次用户缺页的地址解析和失败路径。先讲解，不改代码。 |
| 04 - Block Device | [块设备](drivers/block/README.md) | 从分区上的一次写入追踪到整盘缓存和同步，说明 LBA 换算以及何时允许注销。先讲解，不改代码。 |
| 05 - Character Device | [字符设备](drivers/char/README.md) | 对照 TTY 和 mem 驱动，讲解号段预留、注册、读写和引用计数的完整流程。先讲解，不改代码。 |
| 06 - PCI | [PCI](drivers/bus/pci/README.md) · [AHCI](drivers/storage/ahci/README.md) | 从 PCI 扫描跟到 AHCI 探测和 sda 发布，标出各层对象的创建者和失败处理。先讲解，不改代码。 |
| 07 - Process | [进程](kernel/process/README.md) | 从 do_fork() 追踪子任务的文件引用、地址空间和内核栈，检查失败回滚。先讲解，不改代码。 |
| 08 - Scheduler | [调度](kernel/sched/README.md) | 以两个就绪任务为例，逐步讲解 scheduler_tick()、schedule() 和 swtch() 之间的状态变化。先讲解，不改代码。 |
| 09 - Ext2 | [Ext2](fs/ext2/README.md) | 追踪 Ext2 从挂载到读取普通文件的路径，标出 inode、逻辑块和分区扇区之间的关系。先讲解，不改代码。 |
| 10 - System Call | [系统调用](kernel/syscall/README.md) | 先检查 sys_stat 和 sys_fstat 的实际进度，结合测试列出下一步和边界条件。保留函数体给我实现。 |

以上是学习用的开场语。已有明确开发目标时，直接发送具体任务即可。例如“检查 drivers/core/device.c 的注册失败路径，先给出触发条件，再修复并跑设备核心测试”。

## 选择检查命令

从仓库根目录运行，具体覆盖范围见各模块 README。

| 改动范围 | 首次检查 |
|---|---|
| 启动与根文件系统 | `python -B init/test_rootfs.py` |
| 设备模型与 PCI | `python -B drivers/core/tests/run.py`、`python -B drivers/bus/pci/test_pci.py` |
| VFS 与 DevFS | `python -B fs/vfs/tests/run.py`、`python -B fs/devfs/test_readdir.py --blocks` |
| 字符与块接口 | `python -B drivers/char/mem/test_memdev.py`、`python -B drivers/block/tests/run.py` |
| 调度时间片 | `python -B arch/apic/test_apic.py` |
| Ext2 | `python -B fs/ext2/test_algorithms.py`、`python -B fs/ext2/test_selftest.py` |
| 系统调用 | `python -B kernel/syscall/test_stat.py`，在两个 TODO 完成前会报告未实现 |
| 内存、进程与汇编 | 按[项目说明](README.md)编译内核并在 QEMU 中验证，主机检查仅覆盖部分路径 |

## 交接到新会话

同一工作区能共享文件，关键决策和未完成的任务可以用以下格式交接。只填与下一个任务有关的内容。

```text
模块与目标：
已修改的文件和必须保留的设计：
已运行的检查、结果及未验证项：
下一步和希望我自己实现的部分：
```

示例：设备核心已经统一到 device_register(dev)。下一步检查总线和类别并存时的探测失败路径。保留字符、块接口的索引枚举，先给出测试思路。
