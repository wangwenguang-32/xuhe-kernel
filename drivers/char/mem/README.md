# 内存字符设备

[drivers_init](../../drivers_init.c) 先调用 [memdev_register_driver()](memdev.c) 预留三个字符设备号并登记 `mem_driver`。
TTY 设备发布成功后，`memdev_register()` 通过 `char_publish()` 发布三个[设备对象](../../core/device.c)，同时将各自的字符接口挂入[字符设备链表](../core/char_registry.c)。它们共用 `mem_driver`，因此主设备号相同，次设备号依次为 0、1、2。三个设备各自选择读写操作表。重复注册同一对象保留原设备号。

| 设备 | 非零长度读 | 非零长度写 |
| --- | --- | --- |
| `/dev/null` | 返回 EOF，缓冲区不变 | 丢弃数据，返回写入长度 |
| `/dev/zero` | 填充零字节，返回读取长度 | 丢弃数据，返回写入长度 |
| `/dev/full` | 填充零字节，返回读取长度 | 驱动返回 `CHAR_ERR_NO_SPACE`，DevFS 转成 `VFS_ERR_NO_SPACE` |

零长度请求返回 0。设备和操作表的存储期覆盖内核运行期间。VFS 和字符设备入口保证传输长度不超过 `INT32_MAX`。

## 回归测试

在项目根目录运行 `python drivers/char/mem/test_memdev.py`。测试使用 Clang 检查内核目标，再编译本机程序，覆盖设备注册、共享 inode、读写边界、错误转换和设备同步。测试只模拟中断、文件对象分配和块设备，无需访问真实磁盘。
