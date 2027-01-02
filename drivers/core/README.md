# Device Core · 设备模型

[会话 01](../../SESSIONS.md) · [驱动全貌](../README.md) · [公开接口](../../include/device.h)

设备核心管理设备对象、父子关系、类别和驱动绑定。设备号由字符层和块层各自分配。一个设备可以没有访问接口，也可以同时提供多个接口。

## 从哪读起

| 文件 | 入口和职责 |
|---|---|
| [device.c](device.c) | `device_register()` 检查名称和父设备，验证注册条件，提交设备，再触发总线探测 |
| [driver.c](driver.c) | `driver_register()` 登记只读描述，`driver_bind_locked()` 记录成功绑定 |
| [bus.c](bus.c) | `try_bind()` 检查总线和匹配结果，调用具体总线的探测函数 |
| [class.c](class.c) | 按名称检查类别冲突，按描述对象身份挂接和查询设备 |
| [device_internal.h](device_internal.h) | 登记项的 Slab 分配和遍历边界 |

## 追踪一次注册

1. 创建者长期持有 `struct device`，填入唯一名称、可选父设备和可选类别，核心状态及链表字段初始清零。
2. 有总线时先登记总线，设备的 `driver` 留空。无总线时指定已登记的非总线驱动。类别与总线可以同时存在。
3. `device_register(dev)` 在发布前处理所有可失败的步骤。重复注册同一个对象返回成功，同名的另一个对象会被拒绝。
4. 设备后到时，`bus_probe_device()` 遍历已有驱动。驱动后到时，`bus_probe_driver()` 遍历已有设备。探测成功进入 `DEVICE_ACTIVE`，失败回到 `DEVICE_REGISTERED` 并记录 `probe_error`。注册成功只保证设备已发布。

## 链表与生命周期

设备的 `node`、`driver_node`、`class_node` 分别连接全局、驱动和类别链表。父设备持有 `children` 链表头，子设备通过 `sibling` 挂入。
调用 `device_for_each()`、`device_for_each_child()`、`driver_for_each_device()` 或 `class_for_each_device()` 时，回调返回 0 继续，其他返回值原样传回调用者。

启动阶段单核串行注册，登记项常驻。遍历在关中断时记下首尾节点，恢复调用者的中断状态后再执行回调。即使探测时发布子设备，外层遍历仍在原尾节点停止。若引入动态注销，需先重新设计遍历期间的对象存活规则。现有设备、驱动、总线和类别配额仍有效。

## 验证

从仓库根目录运行 `python -B drivers/core/tests/run.py`。优先阅读 [walk 与 nested 用例](tests/test_device.c)，再运行 `python -B drivers/bus/pci/test_pci.py` 验证注册顺序和控制器到磁盘的关系。
