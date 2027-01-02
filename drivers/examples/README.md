# 从设备注册到 /dev 读写

先看 [demo.c](demo.c) 的 `main()`，再看 [byte.c](byte.c) 和 [ramdisk.c](ramdisk.c)。
示例先调用 `char_registry_init()` 和 `blk_registry_init()`，再让两个驱动分别预留号段。两个驱动各自持有设备对象和访问接口。测试程序负责挂载文件系统，驱动无需认识路径、inode 或文件描述符。

在仓库根目录运行以下命令，需要 Python 和 Clang。

```powershell
python -B drivers/examples/run.py
```

脚本先用内核的 i386 编译参数检查两个驱动，再在宿主机上链接项目的设备核心、字符层、块层、
块缓存、RAMFS、DevFS 和 VFS。页分配、文件对象分配和本地中断由测试环境模拟。
示例没有加入内核的 `obj-y`，不会访问真实磁盘或改变启动时的设备编号。

## 1. 分开看设备和访问接口

[byte.c](byte.c) 把模型对象和字符接口放在驱动自己的结构中。设备核心维护 `dev`，
字符层维护 `cdev`，读写回调通过 `cdev.private_data` 找到本实例的数据。

```text
struct byte_device
  dev      ─────────────► Device Core 管理设备名、驱动、类别和父子关系
  cdev
    owner ──────────────► 指向同一实例中的 dev
    node  ──────────────► 字符接口注册顺序
    region_node ────────► 同一主设备号下的字符接口
    private_data ───────► state
  state
```

[ramdisk.c](ramdisk.c) 用两个独立的静态变量 `ram0_owner` 和 `ram0` 表达同一种关联。
块层通过 `ram0.node` 维护枚举顺序，通过 `ram0.region_node` 将接口挂入其驱动的号段。
驱动需要先[预留号段](../README.md#预留与释放)。传入 `major = 0` 可让系统选择空闲的主设备号。

```text
open("/dev/byte0")                      open("/dev/ram0p1")
    char_device_find("byte0")               blk_device_find("ram0p1")
    inode(type=character, rdev=1:0)         inode(type=block, rdev=1:1)
    char_device_lookup(1:0)                 blk_device_lookup(1:1)
    char_read_device()                      blk_read_device()
    byte_read()                             分区偏移、块缓存、按需调用 ram_read()
```

## 2. 上层提供哪些结构和接口

| 模块 | 核心对象 | 对外职责 |
| --- | --- | --- |
| [公共设备层](../../include/device.h) | `struct device_driver`、`struct device` | 设备身份、驱动绑定、类别和拓扑 |
| [字符设备层](../../include/char_device.h) | `char_device_t`、`char_operations_t` | 分配字符设备号，校验字节数并调用字符回调，保留短读写和错误码 |
| [块设备层](../../include/block_device.h) | `block_device_t`、`block_operations_t` | 分配块设备号，处理扇区范围、分区偏移、缓存和同步 |
| [DevFS](../../fs/devfs/devfs.c) | `vfs_inode_t`、`struct vfs_file_operations` | 名称到设备的绑定、错误码转换、块设备字节偏移到 LBA 的换算 |
| [VFS](../../include/vfs.h) | `vfs_file_t`、`vfs_stat_t` | 提供 `vfs_open()`、`vfs_read()`、`vfs_write()` 等操作，维护打开状态和访问权限 |

### 公共对象的所有权

下面节选与示例相关的字段。完整定义及初始化约定见 [device.h](../../include/device.h)。

```c
struct device_driver {
    const char *name;               /* 一组设备共享的驱动名 */
    const char *description;        /* 可选的展示文本 */
    const struct bus_type *bus;     /* 总线驱动在这里声明匹配规则 */
};

struct device {
    const char *name;               /* 具体实例名，例如 byte0 */
    void *private_data;             /* 驱动自己解释的实例状态 */
    struct device *parent;          /* 例如分区的父设备是整盘 */
    const struct bus_type *bus;
    const struct device_class *dev_class;
    const struct device_driver *driver;
    enum device_state state;
    int probe_error;
    struct list_head node;         /* 全局设备链表节点 */
    /* 驱动、类别和父子关系的链表节点由核心维护 */
};
```

- 驱动定义长期有效的描述、实例、名称、操作表和私有状态。首次注册前把核心字段清零，
  静态对象省略这些字段即可。注册成功后，读写回调更新 `private_data` 指向的状态。
- [设备核心](../core/device.c)检查全局设备名。一个驱动对象的**地址**标识一组设备。
  [驱动注册表](../core/driver.c)在 `driver_register()` 成功时建立 [driver_entry](../core/driver_internal.h)。
  即使还没有发布设备，也能通过 `driver_registered()` 查询驱动。字符层和块层分别在预留号段时确定主设备号，在发布接口时分配次设备号。
- 当前注册在单核上串行进行。重复注册同一个已挂接的接口会保留编号，注销后编号可以复用。
  一批设备逐个注册时，后一个失败会保留之前成功的实例。

### 新建设备或向已有设备追加接口

新建一个设备并发布第一个接口时，可以使用 `char_publish()` 或 `blk_publish()`。
它们先检查名称、操作表、编号和容量，再调用 `device_register()` 注册所属设备，最后把接口挂到链表。
这样接口注册失败时，设备模型中不会留下一个新设备。

当设备已经处于 `DEVICE_ACTIVE` 状态，使用 `char_register()` 或 `blk_register()` 只登记接口。
[多接口示例](../../fs/devfs/test_readdir.c) 的 `check_shared_owner()` 向同一个设备追加了三个接口。
下图中，`controller` 只出现在设备模型中。DevFS 按每个接口自己的 `name` 展示节点。

```text
controller   struct device
    ▲
    ├── control.owner    char_device_t    /dev/control
    ├── log.owner        char_device_t    /dev/log
    └── data.owner       block_device_t   /dev/data
```

接口名为 `NULL` 时，注册函数使用 `owner->name`。多个接口挂到同一个设备时，需要分别给出唯一名称。
`device_find()` 查找模型对象。一个模型对象可以关联多个接口，所以从设备对象无法唯一推导出某个访问接口。

### 按手里已有的信息选接口

| 用途 | 字符设备 | 块设备 |
| --- | --- | --- |
| 联合发布新设备与首个接口 | `char_publish(ch)` | `blk_publish(disk)` |
| 为已有设备追加接口 | `char_register(ch)` | `blk_register(disk)` |
| 按节点名查找 | `char_device_find(name)` | `blk_device_find(name)` |
| 按设备号查找 | `char_device_lookup(id)` | `blk_device_lookup(id)` |
| 按注册次序枚举 | `char_device_get(index)` | `blk_device_get(index)` |
| 按接口指针读取 | `char_read_device()` | `blk_read_device()` |
| 按设备号读取 | `char_read_id()` | `blk_read_id()` |

`byte1` 和 `ram0p1` 的编号都是 `1:1`。[demo.c](demo.c) 在两个节点同时打开时分别调用
`char_read_id()` 和 `blk_read_id()`，检查数据彼此独立。

## 3. 写一个字符驱动

[byte.c](byte.c) 中的 `byte0` 和 `byte1` 各保存一个字节。照着下面的顺序写即可。

1. 定义 `struct byte_state`，给每个实例分配一份长期有效的状态。
2. 实现 `byte_read()` 和 `byte_write()`。第一个参数指明本次操作的实例，
   通过 `device->private_data` 取回它的状态。
3. 创建共享的 `static const struct device_driver` 和 `static const char_operations_t`。
4. 在 `byte_register_driver()` 中调用 `char_device_region_reserve()` 预留两个设备号，然后调用 `driver_register(&byte_driver)`，登记失败时释放号段。
5. 在 `byte_register_devices()` 中发布实例。设置 `dev.name`、`dev.driver`，再把 `cdev.owner` 指向 `dev`。
   填好 `cdev.private_data` 和 `cdev.operations`，调用 `char_publish(&byte->cdev)` 并检查返回值。

两个回调的签名由字符层确定。

```c
static int32_t byte_read(char_device_t *device, void *buffer, uint32_t count);
static int32_t byte_write(char_device_t *device, const void *buffer, uint32_t count);
```

一次请求可以处理少于 `count` 的字节。向 `byte0` 写入两个字节 `"AB"` 时，驱动只接收
`'A'`，返回 `1`。此时读取 `byte1` 仍然得到初始值 `0`。零长度请求由字符层直接返回 0。

可以对照两个项目里的实际驱动。
[TTY](../char/tty/tty_char_device.c) 的多个终端共享操作表，用私有指针选中终端，`tty0` 动态选择当前终端。
[memdev](../char/mem/memdev.c) 的 `null`、`zero`、`full` 共享驱动描述，各自选择操作表。
这两种用法都说明了将操作表放在具体实例中的好处。

## 4. 写一个块驱动

[ramdisk.c](ramdisk.c) 的 `ram0` 有 16 个 512 字节扇区。
为 `block_device_t` 填好 `owner`、`sectors`、`sector_size` 和 `operations`，
把存储区域交给 `private_data`。整盘的 `parent` 为空。先调用 `ramdisk_register_driver()` 为整盘和一个分区预留两个块设备号并登记驱动，
成功后由 `ramdisk_register()` 调用 `blk_publish()` 发布整盘。

```c
static int ram_read(block_device_t *disk, uint64_t lba, uint32_t count, void *buffer);
static int ram_write(block_device_t *disk, uint64_t lba, uint32_t count,
                     const void *buffer);
```

注意上层与后端的参数顺序。调用方写 `blk_read_device(disk, lba, buffer, count)`，
块层调用 `disk->operations->read(disk, lba, count, buffer)`。
后端读写以扇区为单位，成功返回 0，失败返回负值。需要额外刷新硬件缓存时实现可选的 `flush`。

[demo.c](demo.c) 手动构造了一个起点为 4、长度为 8 的分区 `ram0p1`。
正常启动时由 [MBR 扫描](../block/partition/partition.c) 提供分区范围。
分区引用父盘并继承驱动，完整设备号独立。一次写入经过以下步骤。

| 步骤 | 本例中的值 |
| --- | --- |
| VFS 在分区中定位并写入 | 偏移 1024 字节，长度 512 字节 |
| DevFS 检查对齐并换算 | 分区 LBA 2，数量 1 个扇区 |
| 块层检查分区范围并加上起点 | 整盘 LBA 为 4 + 2 = 6 |
| 块缓存接收数据 | 使用整盘对象和 LBA 6 作为缓存键，标记脏扇区 |
| 同步时回写 | `ram_write()` 把 512 字节复制到内存盘偏移 3072 处 |

实际 [AHCI](../storage/ahci/ahci.c) 通过 `pci_driver.probe` 初始化控制器，
再用 `ahci_disk_driver` 和块操作表发布磁盘。PCI 层负责发现硬件，块回调负责整盘传输。
分区起点只由块层加一次。后端调用自身的传输函数，避免重新进入带缓存的块层入口。

## 5. 枚举设备与接口

[demo.c](demo.c) 的 `show_devices()` 依次遍历字符和块接口，打印节点名、设备号和所属驱动。
DevFS 的目录枚举顺序相同。设备号按驱动分配，枚举下标按该类接口的注册顺序排列。
注册多个驱动时，两者通常不同。

如果需要查看某个驱动绑定的全部设备，使用 `device_count_by_driver()` 和 `driver_for_each_device(driver, data, visit)`。
它们统计设备模型中的对象，同一对象提供多个接口时只计算一次。

## 6. 接入内核

接入自己的驱动时，把实现放在对应的驱动目录，通过目录 Makefile 的 `obj-y` 引入。
在头文件声明初始化入口，并在 [drivers/drivers_init.c](../drivers_init.c) 中安排调用顺序。
在 `builtin_drivers_init()` 中登记驱动。软件字符设备随后在 `character_devices_init()` 中发布。
总线硬件匹配后，驱动可以在 `probe` 中发布子设备。子设备的驱动必须在 `probe` 运行前完成注册。
[rootfs_init()](../../init/rootfs.c) 挂载根目录并调用 `vfs_init()` 挂载 DevFS。
注册名写 `byte0`，DevFS 会从字符接口链表解析 `/dev/byte0`。无需在 DevFS 里写设备名分支。

本例的驱动描述只需设置 `.name` 和可选的 `.description`。访问接口类型由所选的注册入口决定。
省略 `.description` 的静态描述对象会将该字段初始化为空指针，显示时应检查它。
