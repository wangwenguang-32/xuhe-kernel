# DevFS · 从文件名到设备接口

[会话 02](../../SESSIONS.md) · [VFS](../vfs/README.md) · [实现](devfs.c) · [挂载入口](../../init/rootfs.c)

DevFS 把已登记的字符和块接口呈现为扁平的设备目录。设备模型中的对象可以没有文件节点，一个对象也可以提供多个访问接口。节点名称来自接口，接口没有指定名称时沿用所属设备名。

## 以打开 /dev/zero 为例

1. `devfs_mount()` 挂接设备目录。路径解析到达目录后，`lookup()` 查找同名访问接口，`inode_for_device()` 准备 inode。
2. `devfs_open_inode()` 根据 inode 类型和 `i_rdev` 查找设备，调用 `char_device_get_ref()`。字符和块设备号可能相同，必须同时看类型。
3. `read_device()` 分派至字符层，最终由 [zero_read()](../../drivers/char/mem/memdev.c) 填充二进制零。块设备使用 `block_read()` 和 `block_write()`，检查字节位置和长度按 512 字节对齐，再转换为相对扇区号。
4. 同一个打开文件可以有多个持有者。最后一次关闭触发 `close_device()`，释放这次打开取得的设备引用。

## 容易混淆的两个位置

- 读取目录时，`file->position` 是接口枚举位置。先遍历字符接口，再遍历块接口，成功输出一项才递增，结束返回 0。设备核心改用回调遍历后，这两个访问层仍保留按下标取接口的函数。
- 读写块节点时，`file->position` 是字节偏移。分区起始 LBA 由[块层](../../drivers/block/README.md)添加，DevFS 不再叠加偏移。

## 验证

从仓库根目录分别运行 `python -B fs/devfs/test_readdir.py` 和 `python -B fs/devfs/test_readdir.py --blocks`。重点检查注册顺序、相同设备号的不同类型、目录结束和重复打开后的引用释放。跨 VFS 修改再运行 `python -B fs/vfs/tests/run.py devices`。
