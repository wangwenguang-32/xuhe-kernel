# 驱动目录规划

第一次接入新设备时，可以从[设备框架与两个可运行的驱动](examples/README.md)开始。
示例从注册一直走到 VFS 读写，只在宿主机测试中创建设备。

设备核心管理设备对象、驱动绑定与拓扑。字符和块设备层分别管理设备号与 I/O。具体驱动负责硬件操作。

## 当前布局

```text
drivers/
├── drivers_init.c       总线、内置驱动和设备的启动顺序
├── device_number.c      号段预留、编号分配与回收、/dev 名称冲突检查
├── core/                驱动和设备注册表
│   ├── driver.c         驱动注册、查询和关联设备
│   ├── driver_internal.h 驱动运行时条目和核心内部查询
│   ├── device.c         设备发布、父子关系、查找和枚举
│   ├── bus.c            总线注册、双向匹配与探测
│   ├── class.c          通用类别注册、计数和枚举
│   └── device_internal.h 设备核心内部的总线和类别接口
├── bus/                 总线枚举、配置与设备发现
│   ├── pci/
│   │   ├── bus.c        注册 PCI 总线、匹配 ID 表、调用驱动的 probe
│   │   ├── driver.c     校验并注册 PCI 驱动
│   │   ├── scan.c       枚举、发布和查询 PCI 设备
│   │   └── pci.c        配置空间读写和 BAR 操作
│   ├── platform/platform.c  平台设备按 compatible 匹配驱动名
│   └── usb/usb.c        已枚举 USB 设备按厂商和产品 ID 匹配
├── block/               通用块设备层
│   ├── blk_device.c     接口注册、发布与注销
│   ├── blk_registry.c   块设备号段、接口链表、查找、枚举与引用计数
│   ├── blk_io.c         按设备或设备号读写、分区换算与同步
│   ├── blk_cache.c      扇区缓存和回写
│   ├── blk_compat.c     保留首块磁盘的旧接口
│   └── partition/       MBR 解析和分区注册
├── storage/             存储控制器与硬盘传输驱动
│   └── ahci/            SATA AHCI
├── char/                通用字节流设备与终端
│   ├── core/            字符设备公共接口
│   │   ├── char_device.c 接口注册、发布与注销
│   │   ├── char_registry.c 字符设备号段、接口链表、查找、枚举与引用计数
│   │   └── char_io.c     按设备指针或设备号读写
│   ├── mem/             null、zero、full
│   └── tty/             终端接口、终端队列
├── input/               输入设备
│   └── keyboard/        当前键盘驱动
└── video/               显示设备
    ├── vga/             VGA
    └── svga/            SVGA
```

## 启动顺序

[drivers_init()](drivers_init.c) 按以下顺序执行，任一步返回错误时停止后续步骤。

1. `device_registries_init()` 先调用 `char_registry_init()` 和 `blk_registry_init()`，分别初始化号段对象的 Slab 缓存。
2. `buses_init()` 依次调用 `platform_bus_init()`、`pci_bus_init()` 和 `usb_bus_init()`，向设备核心登记总线类型。
3. `builtin_drivers_init()` 注册键盘、AHCI 磁盘与控制器、TTY 和内存字符设备驱动。
   [AHCI](storage/ahci/ahci.c) 先为整盘和四个 MBR 主分区预留五个块设备号，登记 `ahci-disk`，再注册 PCI 驱动 `ahci`。如果已经枚举到控制器，
   注册 PCI 驱动时就可能进入 `probe()` 并发布磁盘。
4. `character_devices_init()` 初始化 TTY，发布终端和 `null`、`zero`、`full` 字符接口。
5. `pci_scan_devices()` 枚举 PCI 设备。设备发布时，核心尝试绑定已注册的驱动。

[内核入口](../init/main.c) 等 APIC 初始化成功后才调用 `platform_devices_init()`。
这样，PS/2 键盘进入 `probe` 并启用 IRQ1 时，IOAPIC 已经就绪。

已登记的驱动在本次启动期间常驻，后续初始化失败时仍然保留。总线和驱动都允许重复注册同一个描述对象。
设备的注册顺序取决于 `dev->bus`。

| 设备类型 | 发布前的条件 | 发布时的处理 |
| --- | --- | --- |
| 总线设备 | 先注册总线，`dev->driver` 留空 | `device_register()` 发布硬件。设备和驱动谁先到都可以，由总线匹配并探测 |
| 无总线设备 | 发布前必须用 `driver_register()` 登记 `dev->driver` 指向的描述对象 | `device_register()` 检查驱动并直接绑定，缺少注册时返回 `DEVICE_ERR_INVALID` |

内置驱动先预留号段，再登记驱动。登记失败时归还刚预留的号段。TTY 为六个终端和 `tty0` 预留七个字符设备号。
`memdev_register_driver()` 预留三个字符设备号并登记 `mem` 驱动。随后 `memdev_register()` 调用
`char_publish()` 发布 `null`、`zero`、`full`。三个设备共用同一个驱动条目。

## 从总线设备到 /dev

[公共设备对象](../include/device.h) 同时记录四种关系。`bus` 选择匹配规则，
`driver` 指向绑定成功的驱动，`parent` 指向上一级设备，`dev_class` 记录模型中的类别。
一个设备可以有零个或多个访问接口，DevFS 只展示在字符层或块层注册过的接口。
以一个带 MBR 分区的 AHCI 控制器为例，下面的 PCI 地址只用于演示。

```text
0000:00:1f.2   bus=pci       driver=ahci       无设备号
└── sda        class=block   driver=ahci-disk  /dev/sda
    └── sda1   class=block   driver=ahci-disk  /dev/sda1

i8042-keyboard.0   bus=platform   driver=i8042-keyboard   无设备号
zero               class=char    driver=mem              /dev/zero
```

1. [PCI 扫描](bus/pci/scan.c) 读取配置空间，把每个功能的 `pci_device.dev`
   交给 `device_register()`。此时 `state` 为 `DEVICE_REGISTERED`，`driver` 可以为空。
2. [总线核心](core/bus.c) 只在同一条总线上匹配。设备先到时，新驱动会检查已有设备。
   驱动先到时，新设备会按驱动注册顺序尝试匹配。回调沿用调用者的中断状态。
3. 匹配成功后进入 `DEVICE_PROBING`。[AHCI](storage/ahci/ahci.c) 把控制器设为
   `ahci_disk.parent`，在初始化的最后一步调用 `blk_publish()`。探测成功后，核心把控制器
   加入驱动的设备链表并标记为 `DEVICE_ACTIVE`。失败会记录 `probe_error`，回到
   `DEVICE_REGISTERED`，允许其他驱动接手。设备模型中的父子对象在本次启动期间常驻，驱动应在发布子设备前完成可能失败的准备工作。
4. [分区扫描](block/partition/partition.c) 注册 `sda1`。块层用 `part->parent` 和
   `start_lba` 换算扇区，设备核心用 `part->owner->parent` 和 `device_for_each_child()` 遍历拓扑。
   整盘的 `disk->parent` 为空，`disk->owner->parent` 可以指向控制器。

### 接入新驱动

| 总线 | 设备来源 | 驱动入口与匹配依据 |
| --- | --- | --- |
| [PCI](../include/pci.h) | [pci_scan_devices()](bus/pci/scan.c) 扫描 | [pci_register_driver()](bus/pci/driver.c)，按厂商、设备 ID 和带掩码的类别码[匹配](bus/pci/bus.c) |
| [Platform](../include/platform.h) | 板级代码调用 `platform_register_device()` | `platform_register_driver()`，设备的 `compatible` 对应驱动名 |
| [USB](../include/usb_bus.h) | 主机控制器完成枚举后调用 `usb_register_device()` | `usb_register_driver()`，整机的厂商和产品 ID |

总线驱动内嵌 `struct device_driver`，设置对应的 `.bus`。
请使用表中的专用入口，匹配和探测回调需要通过 `container_of` 取回完整的外层结构。
USB 当前提供注册与匹配，主机控制器、端口枚举和传输仍待实现。

在仓库根目录运行 `python -B drivers/core/tests/run.py` 可查看模拟平台控制器、
USB 设备和字符接口的集成测试。[PCI 测试](bus/pci/tests/test_pci.c) 演示如何用模拟配置空间
验证控制器、磁盘和分区的绑定关系。

## 后续驱动的归属

| 目录 | 放置内容 |
| --- | --- |
| `block/` | 块设备注册、请求分发、通用缓存 |
| `storage/ata/` | IDE/PATA 控制器与 ATA PIO/DMA 传输 |
| `storage/nvme/` | NVMe 控制器、队列与命名空间 |
| `storage/scsi/` | SCSI 命令与磁盘支持 |
| `storage/virtio_blk/` | VirtIO 块设备后端 |
| `char/serial/` | UART、串口字节流设备 |
| `char/mem/` | null、zero、full 等内存字符设备 |
| `input/` | 键盘、鼠标、触摸与输入事件层 |
| `video/` | 显示控制器、帧缓冲与模式设置 |
| `net/` | 网卡驱动；协议栈应独立于驱动目录 |
| `audio/` | 声卡、音频控制器 |
| `usb/` | USB 主机控制器、枚举与公共传输支持 |
| `bus/` | PCI、平台总线及通用设备匹配 |
| `virtio/` | VirtIO 公共传输与 virtqueue；具体设备放对应子系统 |
| `platform/` | 不适合归入其他子系统的平台专用设备 |

未来 USB 键盘放 `input/`，USB 存储放 `storage/`，共享 USB 传输放 `usb/`。
PS/2 控制器若需要键盘和鼠标共享，可提取到 `input/serio/`。
暂不为尚未实现的驱动创建空目录或加入构建。

## 与其他目录的边界

- `fs/` 实现文件系统、路径解析和挂载逻辑。MBR 解析在 `drivers/block/partition/`。
- `mm/`：DMA 所需内存分配、页表与 MMIO 映射，不放设备寄存器协议。
- `arch/`：架构启动、中断控制器、CPU 定时器等架构相关支持；本次不迁移。
- `include/`：保持现有公开头文件路径，避免同时改变调用方接口。

## 命名与构建规则

目录与文件使用小写和下划线；优先使用明确的子系统名或标准缩写。
每个参与构建的目录保留 Makefile，父目录通过 `obj-y += 子目录/` 引入。
同一硬件驱动较小时可保留一个 `.c`；变大后再拆分为寄存器定义、队列和传输实现。
私有头文件与实现同目录，跨子系统公开接口才放到 `include/`。

## 设备管理与访问接口

| 负责的工作 | 实现 | 公开接口 |
| --- | --- | --- |
| 设备名称、父子关系、全局枚举 | [device.c](core/device.c) | [device.h](../include/device.h) |
| 驱动注册、绑定、按驱动枚举 | [driver.c](core/driver.c) | [driver.h](../include/driver.h) |
| 总线注册、匹配与探测 | [bus.c](core/bus.c) | [bus.h](../include/bus.h) |
| 设备类别注册、查找和枚举 | [class.c](core/class.c) | [device_class.h](../include/device_class.h) |
| 字符设备号与字节读写 | [char_registry.c](char/core/char_registry.c)、[char_io.c](char/core/char_io.c) | [char_device.h](../include/char_device.h) |
| 块设备号与扇区读写 | [blk_registry.c](block/blk_registry.c)、[blk_io.c](block/blk_io.c) | [block_device.h](../include/block_device.h) |

### 设备对象和类别

`struct device` 记录名称、父子关系、驱动和类别。用 `device_find(name)` 按全局唯一名称查找，
用 `device_for_each_child(parent, data, visit)` 遍历子设备。全局枚举还包含未绑定的硬件，访问
`dev->driver` 前先检查指针。`driver_registered(driver)` 按描述对象地址检查注册状态。
`driver_find(name)` 返回首个同名驱动，不能用来验证另一个同名描述对象是否已经注册。

`device_class_register()` 登记一个长期有效的类别描述。类别也可在发布首个实例时自动登记。
设备创建者可在注册前设置 `dev->dev_class`，总线设备也能声明类别。所有设备统一调用 `device_register(dev)`。
有总线的设备由总线匹配驱动，无总线设备必须预先指定已登记的驱动。类别独立于绑定状态，等待匹配的设备也可以按类别枚举。
设备发布后，调用者应保持名称、父设备、总线和类别不变。
设备对象和访问接口由驱动分别持有。接口的 `owner` 指向设备，`private_data` 传递该接口自己的状态。
一个设备同时提供多个功能时，每个接口可以有自己的名称、操作表和设备号。
例如同一个存储控制器可以提供字符节点 `control`、`log` 和块节点 `data`。
在[多接口测试](../fs/devfs/test_readdir.c)中，三个节点只对应一个设备模型对象。

| 已知信息 | 获取数量 | 遍历或按下标查找 |
| --- | --- | --- |
| 所有设备 | `device_count()` | `device_for_each(data, visit)` |
| 所有驱动 | `driver_count()` | `driver_for_each(data, visit)` |
| 驱动关联的设备 | `device_count_by_driver(driver)` | `driver_for_each_device(driver, data, visit)` |
| 类别 | `device_count_by_class(cls)` | `class_for_each_device(cls, data, visit)` |
| 字符接口 | `char_device_count()` | `char_device_get(index)` |
| 块接口 | `blk_device_count()` | `blk_device_get(index)` |

设备核心使用只追加的链表。总线、类别和驱动的登记项从各自的 Slab 缓存申请，设备节点内嵌在 `struct device` 中。
原有数量上限仍然生效。遍历开始时记录首尾节点，恢复调用者的中断状态后调用 `visit(object, data)`。
回调返回 0 继续，返回其他值立即停止并将该值传给调用者。回调中新注册的对象留到下次遍历。
例如 `probe()` 发布的子设备会在注册时独立匹配驱动，当前遍历不会重复探测它。

### 独立的设备号空间

[device_id.h](../include/device_id.h) 只定义编码与拆解。高 16 位是主设备号，低 16 位是次设备号，
主设备号 0 保留。编号存放在 `char_device_t.device_id` 或 `block_device_t.device_id`。

[字符层](char/core/char_registry.c)和[块层](block/blk_registry.c)各自持有一个
`device_number_space`，共用[号段管理代码](device_number.c)。一个驱动描述在每个空间内最多占用
一个主设备号，按 `owner->driver` 的地址区分。仅调用 `driver_register()` 不占用设备号。

```text
字符接口注册顺序  a0 ── b0 ── a1          node
主设备号 1        a0 ── a1               region_node
主设备号 2        b0                     region_node
```

- 第一层按主设备号升序链接 [`struct device_region`](device_number.h)。每个号段保存所属驱动、
  当前接口数、下一个可分配的次设备号和次设备号占用位图。
- 第二层通过 `region_node` 链接同一号段的接口。按设备号查找时先定位主设备号，再在这一组匹配完整编号。
  连续访问相同设备号时可复用上一次查找的结果。
- 接口的 `node` 另行维护本类的注册顺序。按名称查找和按下标枚举使用这条链表。
  即使多个驱动交替注册，DevFS 仍按注册顺序先列字符节点，再列块节点。

驱动必须在发布接口前预留号段。自动选择主设备号时，按预留顺序分配最小空闲主设备号。
注册接口时分配号段内最小的空闲次设备号。位图使用相对于 `first_minor` 的偏移，起始编号可以为 65535。
每个号段最多包含 `DEVICE_REGION_SLOTS` 个编号，当前为 32。字符和块接口可以共享同一驱动，但需要分别预留。

[可运行的示例](examples/README.md) 同时发布了四个设备。

| 路径 | 类型 | 设备号 | 查找方式 |
| --- | --- | --- | --- |
| `/dev/byte0` | 字符 | `1:0` | `char_device_lookup(device_id_make(1, 0))` |
| `/dev/ram0` | 块 | `1:0` | `blk_device_lookup(device_id_make(1, 0))` |
| `/dev/byte1` | 字符 | `1:1` | `char_device_lookup(device_id_make(1, 1))` |
| `/dev/ram0p1` | 块 | `1:1` | `blk_device_lookup(device_id_make(1, 1))` |

传递裸设备号时必须同时知道所属类型。例如把块设备号传给字符接口，可能访问同号的字符设备。
[DevFS](../fs/devfs/devfs.c) 用 `(inode->type, inode->i_rdev)` 区分设备文件，打开时调用对应层的查找函数。
读写复用 inode 中的设备指针。根文件系统、MBR 和 Ext2 始终使用块设备号。

### 注册和失败处理

| 场景 | 字符接口 | 块接口 |
| --- | --- | --- |
| 新建一个普通设备并注册首个接口 | `char_publish(ch)` | `blk_publish(blk)` |
| 已有 `DEVICE_ACTIVE` 设备，追加接口 | `char_register(ch)` | `blk_register(blk)` |

1. 驱动先预留号段并登记，再准备长期有效的设备和接口对象。`owner` 必须指向所属设备，`device_id`、两个链表节点、`ref_count` 和核心状态首次使用前清零。
2. 接口名留空指针时沿用 `owner->name`。同一个 `/dev` 下的接口名必须唯一，模型名称独立检查。
3. 追加接口只修改对应的访问层。联合发布会先检查接口、名称、容量和设备号，再注册所属设备，
   最后提交编号并把接口加入两条链表。整个过程在同一个关本地中断的临界区内完成。失败不会消耗新的编号。
4. 同一接口重复注册保留原编号。请勿复制已注册接口的链表指针。创建独立分区设备时，`blk_publish()`
   会把整盘设置为模型父设备并继承它的驱动。分区表槽位和次设备号可以不同。

### 预留与释放

可由系统分配主设备号，也可以指定固定编号。下例为串口驱动预留字符设备号 `4:64` 到 `4:67`。

```c
device_id_t base = char_device_region_reserve(&uart_driver, 4, 64, 4);
if (base == DEVICE_ID_INVALID)
	return CHAR_ERR_NO_SPACE;
```

| 操作 | 字符接口 | 块接口 |
| --- | --- | --- |
| 预留号段 | `char_device_region_reserve(driver, major, first_minor, count)` | `blk_device_region_reserve(driver, major, first_minor, count)` |
| 注销空闲接口 | `char_unregister(ch)` | `blk_unregister(blk)` |
| 释放空号段 | `char_device_region_release(driver)` | `blk_device_region_release(driver)` |

传入 `major = 0` 可自动选择空闲主设备号。预留成功返回首个设备号，越界、同一驱动重复预留、
主设备号已占用或号段对象分配失败时返回 `DEVICE_ID_INVALID`。一个主设备号只属于一个驱动，
预留范围限定该驱动可分配的次设备号。预留本身不创建设备，也不占用接口名。
每个号段对象从本类的 Slab 缓存动态分配。MBR 扫描会预先检查整批分区所需的设备模型空位和号段余量。

注销接口会清除其设备号和链表节点。如果最近一次查找缓存指向该接口，也会清空缓存。释放的次设备号可再次分配。
注销最后一个接口后仍保留号段。调用 `*_device_region_release()` 释放空号段后，再次注册接口前需要重新预留。
所属的 `struct device` 仍然有效，可以用 `char_register()` 或 `blk_register()` 再次挂接接口。

调用 `*_device_get(index)` 按注册顺序枚举接口，引用计数保持不变。只有 `*_device_get_ref(dev)` 返回 0 时，调用者才获得一个引用，并须在使用结束时释放一次。
当前按单核串行管理，注册和注销应与 I/O、目录遍历及分区扫描串行执行。设备核心保持常驻，
这里的接口注销不包含总线热拔插。查询函数返回借用指针，长期使用时须配对调用
`char_device_get_ref()` / `char_device_put_ref()` 或 `blk_device_get_ref()` / `blk_device_put_ref()`。
打开的 DevFS 文件和已加载的 Ext2 实例会持有对应接口。仍有分区、脏扇区或被借用缓存的整盘不能注销。
需要回写时先调用 `blk_sync_device()` 并检查返回值。设备号可以复用，跨启动配置请使用节点名称。

## 字符设备读写

[char_device.h](../include/char_device.h) 声明读写接口，[char_io.c](char/core/char_io.c) 负责检查参数并调用驱动。

| 调用方持有的信息 | 读取 | 写入 |
| --- | --- | --- |
| 已注册的 `char_device_t *dev` | `char_read_device(dev, buf, count)` | `char_write_device(dev, buf, count)` |
| 设备号 `device_id_t id` | `char_read_id(id, buf, count)` | `char_write_id(id, buf, count)` |

例如 DevFS 打开 `/dev/tty2` 后，直接把 `file->inode->char_device` 传给指针接口。
只有设备号时，`char_read_id()` 先调用 `char_device_lookup()`，再把结果交给
`char_read_device()`。写入流程相同。旧的 `char_read()` 和 `char_write()` 继续接收设备号。

`count` 以字节为单位。成功时返回实际传输的字节数，可能小于请求长度。
对有效设备发出零长度请求会直接返回 0。非阻塞终端暂时没有数据时返回
`CHAR_ERR_AGAIN`，向 `/dev/full` 写入非空数据时返回 `CHAR_ERR_NO_SPACE`。

## 块设备和分区

公开接口集中在 [block_device.h](../include/block_device.h)。按调用方已经持有的信息选择入口。

| 调用场景 | 接口 | 实现 |
| --- | --- | --- |
| 注册接口或联合发布 | `blk_register`、`blk_publish` | [blk_device.c](block/blk_device.c) |
| 按名称或设备号查找 | `blk_device_find`、`blk_device_lookup` | [blk_registry.c](block/blk_registry.c) |
| 枚举块设备 | `blk_device_count`、`blk_device_get` | [blk_registry.c](block/blk_registry.c) |
| DevFS 或 MBR 已持有设备指针 | `blk_read_device`、`blk_write_device`、`blk_sync_device` | [blk_io.c](block/blk_io.c) |
| Ext2 已持有设备号 | `blk_read_id`、`blk_write_id`、`blk_sync_id` | [blk_io.c](block/blk_io.c) |
| 旧代码默认访问首块盘 | `blk_read`、`blk_write`、`blk_zero_sectors`、`blk_cache_get` | [blk_compat.c](block/blk_compat.c) |

按设备号调用时，块层先查找设备，再进入相同的读写流程。读写的 `count` 以扇区为单位。
例如，分区起点为 2048 时，读取分区的第 10 号扇区和读取整盘的第 2058 号扇区命中同一条缓存。
同步分区会写回所在整盘的脏扇区，`blk_sync()` 则同步所有整盘。

- 块层支持 512 字节扇区。整盘和分区调用 `blk_read_device()`、`blk_write_device()` 时都使用相对 LBA。
  分区由 `parent` 和 `start_lba` 描述，沿用整盘驱动并取得独立次设备号。
- [MBR 扫描](block/partition/partition.c) 在注册一批分区前先检查全部名称和容量。
  分区名保留原始主分区槽号，次设备号按注册顺序产生。当前未实现 GPT 或 EBR 遍历。
- 每次成功调用 `blk_cache_get()` 后都要用 `blk_cache_put()` 归还缓存节点。
- 写入成功表示数据进入缓存。`blk_sync()` 回写脏扇区，并调用整盘可选的 `flush` 回调。
  AHCI 目前没有实现 ATA FLUSH CACHE，回写成功不能保证断电后数据仍在。

## 验证

在仓库根目录执行以下命令。测试使用模拟硬件和宿主机内存，不访问真实磁盘。

```powershell
python -B drivers/examples/run.py
python -B drivers/core/tests/run.py
python -B drivers/bus/pci/test_pci.py
python -B drivers/block/tests/run.py
python -B drivers/char/mem/test_memdev.py
python -B drivers/char/tty/test_terminals.py
python -B fs/devfs/test_readdir.py --blocks
python -B fs/vfs/tests/run.py
python -B init/test_rootfs.py
```
