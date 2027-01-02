# Block Device · 块设备

[会话 04](../../SESSIONS.md) · [块设备接口](../../include/block_device.h) · [AHCI](../storage/ahci/README.md)

块层以 512 字节扇区为单位处理 I/O。整盘和分区均使用 `block_device_t`。设备模型中的 `owner->parent` 描述拓扑，块接口的 `parent` 指向用于换算扇区的整盘。

## 接入一个驱动

1. [启动代码](../drivers_init.c) 调用 `blk_registry_init()`。驱动通过 `blk_device_region_reserve()` 预留整盘和分区所需的设备号，再登记驱动。驱动登记失败时归还空号段。
2. [blk_device.c](blk_device.c) 的 `blk_publish()` 可以同时发布新设备和首个接口。已有活动设备追加接口时使用 `blk_register()`。
3. [blk_registry.c](blk_registry.c) 负责查询、枚举和引用计数。长期保存查询结果前取得 `blk_device_get_ref()`，成功后配对调用 `blk_device_put_ref()`。
4. [分区扫描](partition/partition.c) 解析 MBR，检查整批分区的号段余量和设备容量。分区沿用整盘驱动，次设备号与 MBR 槽号可以不同。

## 追踪分区写入

在 [blk_io.c](blk_io.c) 中从 `blk_write_id()` 进入 `blk_write_device()`，再看 `store_sectors()` 和 `resolve_range()`。先在分区内检查范围，再加一次 `start_lba`。例如起始扇区为 2048，分区 LBA 3 对应整盘 LBA 2051。

[缓存](blk_cache.c) 用整盘对象和绝对 LBA 定位扇区。写入成功时数据可能仍在脏缓存中，调用 `blk_sync_device()` 并检查返回值才能确认该整盘的同步结果。分区共享整盘缓存，卸下分区不会清空整盘缓存。

设备有使用者时禁止注销。整盘另需检查子分区、未回写扇区和仍被借用的缓存节点。注销最后一个接口后号段继续保留，驱动可显式调用 `blk_device_region_release()`。块接口注销不移除常驻的设备模型对象。

## 验证

- `python -B drivers/block/tests/run.py` 检查越界、分区换算、缓存、回写重试和注销条件。
- `python -B drivers/examples/run.py` 用内存磁盘追踪相对 LBA 和整盘 LBA。
- `python -B fs/devfs/test_readdir.py --blocks` 检查文件层的字节偏移与块设备访问。

这些测试使用主机后端。更改 DMA 或寄存器访问时，还需单独验证真实的控制器路径。
