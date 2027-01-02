# System Call · 系统调用

[会话 10](../../SESSIONS.md) · [编号与寄存器帧](../../include/syscall.h) · [VFS](../../fs/vfs/README.md) · [内存管理](../../mm/README.md)

## 从用户态到内核

[syscall_entry.S](syscall_entry.S) 的 `system_call` 保存段寄存器和通用寄存器，将当前栈帧传给 [syscall_dispatch()](syscall_table.c)。EAX 选择调用号，EBX、ECX、EDX 按具体调用提供参数。分发器记录用户栈指针，汇编把返回值放入保存 EAX 的槽位，恢复寄存器并执行 `iret`。

修改帧布局时同时核对 [do_fork()](../process/fork.c) 构造的子任务返回帧。子任务首次调度经 `fork_return` 进入同一段恢复代码。

## 用户缓冲区

[file_syscalls.c](file_syscalls.c) 中的 `user_range()` 逐页验证范围，`copy_user()` 通过临时映射逐页复制。读文件时用户缓冲区必须可写，写文件时用户缓冲区必须可读。路径使用 `copy_user_path()`。VFS 接收内核缓冲区。

## 当前学习任务

| 系统调用 | 已接通的部分 | 待完成的部分 |
|---|---|---|
| `SYS_FSTAT` | 分发器、`vfs_fstat()` 和结果复制辅助函数 | 检查 fd 对应的文件槽，用已打开文件查询元数据 |
| `SYS_STAT` | 分发器、`vfs_stat()` 和路径复制辅助函数 | 从用户路径查询元数据，处理失败与结果回传 |

两个处理函数目前都返回 `SYS_ERR_NOT_IMPLEMENTED`（-38）。实现时检查错误传播、无效地址、跨页结果缓冲区，以及查询前后文件位置和引用是否保持不变。定义系统调用编号本身不代表功能已经完成。

## 验证

在仓库根目录运行 `python -B kernel/syscall/test_stat.py fstat` 或 `python -B kernel/syscall/test_stat.py stat`，去掉最后的参数可检查两项。测试使用主机环境，不能覆盖实际的 Ring 3 入口与中断返回。现有 TODO 保留给开发者实现。
