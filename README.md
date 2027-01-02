# 序核 · Xuhe Kernel

[模块与会话导航](SESSIONS.md) · [开发协作约定](AGENTS.md)

**序核（`xuhe-kernel`）是一个面向学习与实验的 x86 32 位操作系统内核，使用 C 和 GNU 汇编开发，通过 GRUB Multiboot2 引导。**

“序”取建立秩序之意：内核通过内存管理、任务调度、设备与文件系统，为程序组织资源和执行环境。项目目前以 QEMU 的 Q35 单核环境为主要运行目标，采用高半区内核布局，并提供一个编译进内核镜像的用户态 init 示例。

## 当前功能

下表描述当前源码提供的能力；源码回归、QEMU 启动与真实硬件验证是不同层次的验证。

| 模块 | 已有能力 | 当前范围 |
| --- | --- | --- |
| 启动与异常 | Multiboot2 信息解析、内存布局输出、GDT/TSS、IDT、异常现场输出 | BIOS + GRUB 启动示例；尚无完整 UEFI 启动流程 |
| 中断与调度 | xAPIC、IOAPIC、LAPIC 定时器、时间片轮转、汇编上下文切换 | 单核；不支持 SMP、x2APIC 和完整 ACPI 中断拓扑 |
| 物理内存 | NORMAL/HIGHMEM 分区、伙伴系统、GFP 放置标志、物理页引用计数 | 低端内存上限 896 MiB；非 PAE 32 位分页 |
| 内核内存 | 直接映射、slab、kmalloc/kzalloc、vmalloc、MMIO 映射、DMA 辅助接口、持久高端页映射 | GFP 标志尚无 Linux 的睡眠、回收、迁移语义 |
| 用户内存 | VMA、brk、匿名页按需分配、栈向下扩展、fork 写时复制、用户缓冲区校验、退出时回收地址空间 | 尚无 mmap/munmap 系统调用、文件映射和 swap |
| 设备框架 | [统一设备模型](drivers/README.md)、PCI 枚举、Platform 键盘、USB ID 匹配、独立的字符与块设备号空间 | 启动期注册，USB 主机控制器和设备枚举尚未实现 |
| 存储 | AHCI DMA 读写、块缓存、MBR 主分区视图与偏移转换 | 控制器 8086:2922、端口 0、单磁盘、512 字节逻辑扇区；轮询完成 |
| 文件系统 | VFS、通用 inode、挂载点、打开文件句柄、DEVFS、RAMFS、Ext2 | Ext2 支持普通文件创建/读写/截断/删除、目录创建与删除；并非完整特性覆盖 |
| 终端 | VGA 文本输出、键盘输入、6 个固定虚拟终端、输入编辑和回显 | Alt+F1～F6 切换；尚无 shell、PTY、作业控制和完整阻塞读 |
| 用户程序 | Ring 3 init、int 0x80 系统调用、每进程文件表 | init 为内嵌演示程序；尚无通用 ELF 加载器、exec 和标准 C 库 |

目前接入的系统调用包括 `exit`、`fork`、`read`、`write`、`open`、`close`、`brk`、`sched_yield`，以及项目自己的等待唤醒、控制台输出调用。部分编号沿用 Linux i386 ABI，但打开标志、错误码和运行环境尚不兼容 Linux；定义了 `SYS_WAITPID` 不代表已经实现 `waitpid`，僵尸任务的栈与 PID 仍等待后续回收机制。

## 源码结构

```text
xuhe-kernel/
├── arch/
│   ├── boot/              # Multiboot2 入口、早期分页、GRUB 配置
│   ├── apic/              # LAPIC、IOAPIC 与本地定时器
│   ├── acpi/              # ACPI 基础解析
│   └── rtc/               # 实时时钟
├── init/                  # main、根文件系统初始化、用户 init
├── kernel/
│   ├── process/           # 任务创建、fork、PID 与退出
│   ├── sched/             # 调度策略与上下文切换
│   ├── interrupt/         # IDT 和中断/异常汇编入口
│   ├── fault/             # CPU 异常处理
│   ├── syscall/           # 系统调用入口、分发与文件调用
│   ├── logging/           # 格式化输出和串口辅助输出
│   ├── core/              # 链接符号等核心辅助代码
│   └── memory/            # 页引用计数兼容接口
├── mm/                    # 伙伴系统、slab、分页、VMA 与内核映射
├── drivers/
│   ├── core/              # 设备、驱动、总线、类别及父子关系
│   ├── bus/               # PCI 枚举及 PCI、Platform、USB 匹配规则
│   ├── block/             # 通用块设备、缓存与分区
│   ├── char/              # 通用字符设备、内存设备与 TTY
│   ├── storage/ahci/      # AHCI 存储控制器
│   ├── input/             # 键盘等输入设备
│   └── video/             # VGA 等显示后端
├── fs/
│   ├── vfs/               # 文件接口、inode、路径与挂载管理
│   ├── devfs/             # /dev 设备文件系统
│   ├── ramfs/             # 内存文件系统
│   └── ext2/              # Ext2 文件系统
├── include/               # 公共头文件
├── information/           # 硬件与内核学习资料
├── Makefile               # 顶层构建入口
├── Makefile.build         # 递归编译与头文件依赖规则
├── linker.lds             # 内核链接布局
├── compile_flags.txt      # clangd 编辑器解析参数
├── run.sh                 # 本地 QEMU 启动脚本
└── update.sh              # 更新已有镜像的内核与 GRUB 配置
```

`kernel.bin`、目标文件和磁盘镜像是本地构建或运行产物。镜像不由 `make` 自动生成，首次运行需要单独准备。

## 构建环境与编译

构建和制作引导镜像的命令以 Linux 为准，需要：

- GNU Make、支持 i386 的 GCC 和 GNU binutils；可使用 `i686-elf-` 交叉工具链。
- QEMU 的 `qemu-system-i386`。
- GRUB 的 `i386-pc` 模块及 `grub-install`、`grub-file`；部分发行版命令名为 `grub2-install`、`grub2-file`。
- 制作镜像时使用 util-linux 的 `sfdisk/losetup`、e2fsprogs 的 `mkfs.ext2`，以及挂载工具。
- 运行源码回归时使用 Python 3 和 `pycparser`。

在仓库根目录编译，选择一种工具链：

```bash
# 使用能够生成 32 位代码的宿主 GCC
make

# 或使用 i686 裸机交叉工具链
make CROSS_COMPILE=i686-elf-
```

默认日志用 `CC`、`AS` 和 `LD` 标明编译、汇编和链接步骤，路径相对于仓库根目录。`READY kernel.bin` 表示目标已就绪。使用 `make V=1` 查看完整命令，使用 `make -s` 隐藏进度。编译器和链接器的警告、错误会照常显示。

产物名为 `kernel.bin`，实际格式是 ELF32，可由 GRUB 的 `multiboot2` 命令加载。构建还会生成 `*.o`、`built-in.o` 和 `.*.o.d`；其中依赖文件用于在头文件变化后重新编译相关源文件。

可选检查：

```bash
grub-file --is-x86-multiboot2 kernel.bin
```

命令成功时退出状态为 0。顶层 `make clean` 清理目标文件和内核，`make distclean` 还清理依赖文件。

## 准备引导镜像

默认使用原始格式磁盘镜像 `disk.img`，采用 MBR 分区表。下面给出一个布局示例：

| 客体设备 | 大小 | 用途 |
| --- | --- | --- |
| `/dev/sda1` | 128 MiB | Ext2 引导分区，存放 GRUB、内核与配置 |
| `/dev/sda2` | 256 MiB | Ext2 根文件系统，挂载为 `/` |
| `/dev/sda3` | 128 MiB | 可选的独立 Ext2 测试分区 |
| 其余空间 | 约 511 MiB | 暂不分区 |

### 首次创建镜像

以下步骤仅用于新建镜像。如果已有可引导的 `disk.img`，跳到“更新已有镜像”。

先创建一个新文件；`noclobber` 会在同名文件已存在时终止这组命令：

```bash
(
    set -euo pipefail
    set -o noclobber
    : > disk.img
    truncate -s 1G disk.img
    sfdisk disk.img <<'EOF'
label: dos
unit: sectors

start=2048, size=262144, type=83, bootable
start=264192, size=524288, type=83
start=788480, size=262144, type=83
EOF
)
```

上面的 `sfdisk` 输入使用现代 util-linux 语法；若提示 `unrecognized input: dos`，需要换用支持该脚本格式的版本。

将新镜像关联为 loop 设备：

```bash
LOOP_DEV=$(sudo losetup --find --show --partscan disk.img)
echo "$LOOP_DEV"
lsblk "$LOOP_DEV"
```

确认出现 `p1/p2/p3` 后，格式化刚刚创建的三个分区。使用明确的 Ext2 特性集合，避免主机默认启用当前内核不支持的特性：

```bash
sudo mkfs.ext2 -b 1024 -I 128 -O none,filetype,sparse_super "${LOOP_DEV}p1"
sudo mkfs.ext2 -b 1024 -I 128 -O none,filetype,sparse_super "${LOOP_DEV}p2"
sudo mkfs.ext2 -b 1024 -I 128 -O none,filetype,sparse_super "${LOOP_DEV}p3"
```

安装 BIOS GRUB 并复制内核、配置；执行前应已生成 `kernel.bin`：

```bash
mkdir -p hdc
sudo mount "${LOOP_DEV}p1" hdc
sudo install -D -m 0644 kernel.bin hdc/boot/kernel.bin
sudo install -D -m 0644 arch/boot/grub.cfg hdc/boot/grub/grub.cfg
sudo grub-install \
    --target=i386-pc \
    --boot-directory="$PWD/hdc/boot" \
    --modules="part_msdos ext2 multiboot2" \
    --recheck \
    "$LOOP_DEV"
sync
sudo umount hdc
sudo losetup -d "$LOOP_DEV"
```

GRUB 安装目标是镜像对应的整个 loop 设备，`--boot-directory` 指向已挂载的第一分区中的 `boot` 目录。如果中途某一步失败，先检查并完成卸载、分离 loop 设备，再启动 QEMU。

### 更新已有镜像

`update.sh` 负责将 `kernel.bin` 和 `arch/boot/grub.cfg` 安装到已有镜像的引导分区，并正常卸载、分离 loop 设备；它不创建分区、不格式化文件系统，也不执行首次 GRUB 安装。

```bash
sudo bash update.sh

# 使用其他镜像或其他 MBR 主分区作为引导分区
sudo env IMG_FILE="$PWD/disk-other.img" PARTITION_NUM=1 bash update.sh
```

更新镜像或在主机挂载其分区前，应先停止使用该镜像的 QEMU；启动 QEMU 前应卸载主机挂载的镜像分区。

## GRUB 参数与根文件系统

配置模板位于 [arch/boot/grub.cfg](arch/boot/grub.cfg)，核心内容为：

```grub
search --no-floppy --file --set=root /boot/kernel.bin
multiboot2 /boot/kernel.bin root=/dev/sda2
boot
```

这里有两个不同的“根”：

- GRUB 的 `root`：定位包含 `/boot/kernel.bin` 的引导分区。
- 内核参数 `root=/dev/sda2`：选择内核挂载为 `/` 的 Ext2 设备。

内核通过 `blk_device_find()` 在[块接口链表](drivers/block/blk_registry.c)中查找根块设备，必要时扫描 MBR 主分区，然后用[块设备层](drivers/block/blk_registry.c)分配的设备号挂载 Ext2。随后检查或创建 `/dev` 目录，将 DEVFS 挂载到 `/dev`。启动时无需通过设备文件查找根分区。

当前要求恰好提供一个有效的 `root=/dev/<设备名>`，未提供或挂载失败会停止启动。尚不支持 `UUID=`、`PARTUUID=`、GPT 和扩展分区扫描。

## 在 QEMU 中运行

已有可引导镜像后，可以使用仓库脚本：

```bash
bash run.sh
```

也可直接运行与当前脚本相同的配置：

```bash
qemu-system-i386 \
    -machine q35 \
    -smp 1 \
    -m 1G \
    -drive file=disk.img,format=raw,if=none,id=disk0 \
    -device ide-hd,bus=ide.0,drive=disk0 \
    -vga vmware \
    -d int,cpu_reset -D debug.log
```

在 Q35 下，这里的磁盘接入板载 ICH9 AHCI 控制器的第一个端口，与当前驱动范围对应。调试输出写入 `debug.log`；不需要记录异常和 CPU 复位时，可去掉最后一行参数。当前内核使用 VGA 文本输出，尚未实现图形桌面。

启动流程：

```text
GRUB Multiboot2
  → 早期分页与高半区入口
  → main：IDT、启动信息解析
  → 启动位图分配页表，切换到正式内核页目录
  → 伙伴系统接管 NORMAL 和 HIGHMEM，停用启动位图
  → 建立内核映射窗口，启用高端页分配并初始化堆
  → 初始化字符和块设备号空间，再初始化 Platform、PCI、USB 总线
  → 登记键盘、AHCI 磁盘与控制器、TTY 和内存字符设备驱动
  → 发布终端和 null、zero、full 字符设备
  → PCI 枚举、AHCI 探测与磁盘注册
  → Ext2 根文件系统与 /dev 挂载
  → 可选 Ext2 自测
  → 初始化 APIC，通过 Platform 总线发布并探测 PS/2 键盘
  → idle/init 与定时器初始化
  → 首次调度，init 进入用户态
```

正常启动时会输出物理内存统计、根分区挂载结果和任务创建信息。用户 init 会演示控制台输出、通过 VFS 打开/写入/关闭 `/dev/tty0`，并执行堆扩展、读写缺页、跨页复制和堆收缩测试。内存冒烟测试成功后应出现：

```text
[user init] brk/demand paging passed.
```

演示结束后 init 进入等待唤醒状态，idle 在无可运行任务时执行 `hlt`。Alt+F1～F6 切换终端，但不会自动启动多个 shell。

## 从启动位图切换到伙伴系统

1. [bootmem.c](mm/bootmem.c) 根据 Multiboot2 内存布局建立位图，保留固件、内核、启动信息和模块占用的页。临时直接映射只覆盖前 8 MiB，建表期间只能在这里分配。
2. [direct_map.c](mm/direct_map.c) 逐页申请 224 张页表，建立 896 MiB 直接映射。建表失败时回滚已申请的页表。切换 CR3 后，两个区域的页描述符数组可从全部可用低端内存中分配，每个数组需要一段连续空间。
3. [physical_memory.c](mm/physical_memory.c) 停止位图分配，将 NORMAL 和 HIGHMEM 的空闲区间一次性交给 [buddy.c](mm/buddy.c)，随后停用启动位图。内核从正式页目录读取直接映射页表的物理地址，将这些页标为已分配，初始引用计数为 1。页描述符数组保持保留状态。
4. 两个区域的空闲页都已计入统计。PKMAP 页表从 NORMAL 分配。PKMAP 就绪前，`GFP_HIGHUSER` 可按低端保留策略回退到 NORMAL，`GFP_HIGHMEM_ONLY` 返回 0。PKMAP 就绪后即可分配高端页。停用后的位图仍占用 128 KiB 静态存储空间。

## 用户栈增长

init 初始仍只有一页用户栈，但栈 VMA 已标记 `VM_GROWSDOWN`。用户态发生非存在页异常时，内核使用异常现场中的 ESP 判断是否允许向下增长：

- 栈顶为 `0xC0000000`，最低可增长到 `0xBFF00000`，最大范围为 1 MiB。
- `[0xBFEFF000, 0xBFF00000)` 保留为未映射保护页；堆和普通匿名区域必须位于其下方，避免占据未来栈空间。
- 初次扩展的故障地址可以在用户 ESP 以上；低于 ESP 时最多允许 32 字节偏差，以覆盖 push/pusha 等压栈操作。先减小 ESP 再访问大块局部变量，也可以跨多页扩展。
- 扩大同一个 VMA，只为本次访问页分配清零物理内存；中间尚未访问的页继续按需分配。分配或映射失败时恢复原 VMA 下界和 `mm->stack_start`。
- 系统调用入口保存用户 ESP，`read()` 等向尚未触碰的新栈缓冲区写入时也使用同样的扩栈检查。fork 继承增长属性，已有栈页通过 COW 隔离，新扩展的页分别分配。
- 恢复 ESP 不会自动缩小栈；当前只支持一个位于用户空间顶部的增长栈，不包含线程栈管理。

init 中另有一个三页栈增长示例；在实际构建、启动并通过测试后应显示：

```text
[user init] stack growth passed.
```

该示例位于 [init/user_init.S](init/user_init.S)。当前仓库没有独立的栈增长主机测试。可先按[内存管理说明](mm/README.md)检查 C 接口，再在 QEMU 中验证异常返回、CR3 和实际指令执行。

## 测试与验证

### 主机端源码回归

PCI 模拟、设备核心和 DevFS 测试需要宿主机 Clang。Python 源码解释测试使用 pycparser。

```bash
python -m pip install pycparser
```

在仓库根目录按需运行：

| 覆盖内容 | 命令 |
| --- | --- |
| 块设备范围、缓存与回写 | `python -B drivers/block/tests/run.py` |
| 内存字符设备 | `python -B drivers/char/mem/test_memdev.py` |
| DevFS 字符和块节点 | `python -B fs/devfs/test_readdir.py --blocks` |
| 设备拓扑、分类、总线匹配与注册容量 | `python drivers/core/tests/run.py` |
| PCI 枚举、驱动匹配、AHCI 地址交接和分区拓扑 | `python drivers/bus/pci/test_pci.py` |
| APIC、定时器与调度 tick 边界 | `python arch/apic/test_apic.py` |
| TTY 输入编辑、回显、流控与队列 | `python drivers/char/tty/test_line_discipline.py` |
| 固定终端、屏幕、键盘与设备路由 | `python drivers/char/tty/test_terminals.py` |
| VFS 设备分发、inode 与文件句柄引用 | `python fs/vfs/tests/run.py devices` |
| RAMFS / Ext2 的打开路径与文件操作 | `python fs/vfs/tests/run.py open` |
| Ext2 块映射、位图分配和目录记录算法 | `python fs/ext2/test_algorithms.py` |
| Ext2 自测参数、目标检查与失败处理 | `python fs/ext2/test_selftest.py` |
| 启动参数、分区命名、根文件系统和 /dev 初始化 | `python init/test_rootfs.py` |

这些脚本解释执行实际 C 源码的 AST，并模拟分配器、硬件或 I/O 后端，不需要构建内核。它们无法代替编译链接、真实页表切换、`iret`、DMA 和客体磁盘一致性验证。

安装 Clang 后，运行 `python fs/vfs/tests/run.py` 可一次检查文件系统类型注册、设备分发和文件打开流程。单独检查注册表可运行 `python fs/vfs/tests/run.py registry`。

### 客体 Ext2 自测

在 GRUB 的 `multiboot2` 行追加一个独立测试分区：

```grub
multiboot2 /boot/kernel.bin root=/dev/sda2 ext2_selftest=/dev/sda3
```

自测会实际写入选定分区，因此应使用专用测试分区。它默认关闭，拒绝根设备和已经挂载的文件系统；运行时覆盖创建、跨块读写、稀疏文件、截断、打开后删除、目录和块/inode 复用，并在成功后清理本次创建的测试文件。

所以，自测显示 PASS 后，第三分区通常不会留下测试文件。PASS 检查数以实际输出为准；宿主端的 `test_selftest.py` 只验证自测控制流程，不执行这些磁盘读写。

停止 QEMU 后，可重新关联镜像，对未挂载的测试分区进行只读一致性检查：

```bash
sudo e2fsck -fn "${LOOP_DEV}p3"
```

这里的 `LOOP_DEV` 应是重新关联镜像后实际获得的设备路径，使用完成后将其分离。Ext2 无日志，AHCI 尚未实现 ATA 设备缓存刷新；`vfs_sync()` 不代表掉电后持久性保证。

## 编辑器与代码风格

- 使用 [compile_flags.txt](compile_flags.txt) 为 clangd 提供 i386 目标、头文件目录和 freestanding 解析参数，新增源文件无需逐项维护编译数据库。
- Cursor / VS Code 可配合 clangd 扩展进行定义跳转和引用查找。`.vscode/settings.json` 中的 clangd 路径是本机配置，换环境后需按安装位置调整。
- clangd 的解析参数与 Makefile 构建参数分别维护；语法检查通过不等于内核构建或运行验证通过。
- C 代码使用 Linux 内核风格的缩进和大括号布局，条件与 `return` 分行；格式化配置见 [.clang-format](.clang-format)。

## 模块文档与后续方向

| 内容 | 文档 |
| --- | --- |
| 用户地址空间、栈增长、缺页与 COW | [mm/user_vm.c](mm/user_vm.c)、[include/user_vm.h](include/user_vm.h) |
| APIC 与定时器 | [arch/apic/README.md](arch/apic/README.md) |
| PCI 设备与驱动匹配 | [drivers/bus/pci/README.md](drivers/bus/pci/README.md) |
| AHCI 支持范围 | [drivers/storage/ahci/README.md](drivers/storage/ahci/README.md) |
| TTY 与固定终端 | [drivers/char/tty/README.md](drivers/char/tty/README.md) |
| VFS、inode、设备文件与打开句柄 | [fs/vfs/README.md](fs/vfs/README.md) |
| Ext2 实现、限制与测试 | [fs/ext2/README.md](fs/ext2/README.md) |

后续可继续完善 ELF/exec 与用户程序运行环境、waitpid 和任务回收、匿名及文件 mmap、阻塞 I/O、设备中断完成与恢复、多磁盘、帧缓冲输出和图形界面。这些内容目前属于待实现方向。
