# Character Device · 字符设备

[会话 05](../../SESSIONS.md) · [字符接口](../../include/char_device.h) · [TTY](tty/README.md) · [内存字符设备](mem/README.md)

一个 `char_device_t` 表示一个可按字节读写的接口。`owner` 指向设备模型对象，`operations` 定义驱动回调，`private_data` 保存该接口的实例状态。

## 注册顺序

1. [启动代码](../drivers_init.c) 初始化字符注册表。驱动调用 `char_device_region_reserve()`，再调用 `driver_register()`。登记失败时释放刚预留的空号段。
2. [TTY](tty/tty_char_device.c) 为六个固定终端和活动终端入口 tty0 预留编号。[mem](mem/memdev.c) 为 null、zero、full 预留编号。
3. [char_device.c](core/char_device.c) 的 `char_publish()` 同时发布新设备和首个接口，`char_register()` 给已有活动设备追加接口。未预留号段时注册失败。
4. [char_registry.c](core/char_registry.c) 将接口加入全局接口链表和驱动号段链表。两条链表分别使用 `node` 和 `region_node`，枚举下标与次设备号不能混用。

## 追踪一次读取

从 [DevFS](../../fs/devfs/README.md) 打开 `/dev/zero`，找到接口并增加引用。读请求进入 [char_io.c](core/char_io.c) 的 `char_read_device()`，检查注册身份、缓冲区和长度，再调用 `zero_read()`。直接按设备号访问时，`char_read_id()` 也会进入同一条路径。

| 接口 | 读取 | 写入 |
|---|---|---|
| null | 立即返回 0，表示 EOF | 丢弃数据并返回字节数 |
| zero | 填充二进制零并返回字节数 | 丢弃数据并返回字节数 |
| full | 同 zero | 零长度成功，非零写入返回空间不足 |

查询返回借用指针。只有 `char_device_get_ref()` 成功后才配对调用 `char_device_put_ref()`。引用未归零时 `char_unregister()` 返回忙。注销后次设备号可以复用，预留的号段需要另行释放。

## 验证

- `python -B drivers/char/mem/test_memdev.py` 检查 EOF、清零范围、空间不足和关闭路径。
- `python -B drivers/char/tty/test_terminals.py` 检查终端初始化、切换与路由。
- `python -B drivers/char/tty/test_line_discipline.py` 检查行编辑、回显、EOF 与队列边界。
