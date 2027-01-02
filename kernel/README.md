# Kernel source layout

- core/: exported linker symbol addresses.
- process/: task initialization, fork, PID allocation and initial user task.
- sched/: scheduler and assembly context switch.
- interrupt/: IDT setup and interrupt entry assembly.
- syscall/: syscall entry and dispatch table.
- fault/: processor exception handlers.
- logging/: formatted output and early serial diagnostics.
- memory/: physical-page reference tracking used by COW.

Public headers and exported assembly symbols retain their established names.
The top-level linker.lds places the kernel after the page-aligned boot image.
Serial remains an early diagnostic backend; a future general UART driver belongs
in drivers/char/serial/.

## 模块入口

| 模块 | 建议追踪的路径 |
|---|---|
| [进程](process/README.md) | 从 init_task() 到 do_fork()，检查任务页、文件引用和 PID 的生命周期 |
| [调度](sched/README.md) | 从 scheduler_tick() 到 schedule()，再对照 context_switch.S 的保存顺序 |
| [系统调用](syscall/README.md) | 从 system_call 到 syscall_dispatch()，再到具体的文件操作 |
| [内存管理](../mm/README.md) | 从 [缺页处理](fault/page_fault.c) 到 vm_handle_fault()，检查页权限和写时复制 |

## 接口边界

- [系统调用编号和寄存器帧](../include/syscall.h) 与 [C 分发器](syscall/syscall_table.c) 共同决定可用调用。分发器处理未实现的编号并返回 -38。stat 和 fstat 已有入口，处理函数仍保留 TODO。
- 用户态缺页先尝试恢复。成功后返回原指令，无法恢复时当前用户任务退出。跟踪 fork 时需要一起检查页引用、返回栈布局和失败清理。
- [上下文切换](sched/context_switch.S) 与 [任务结构](../include/process.h) 使用相同的保存顺序。项目面向单核，PID 和页引用操作依赖串行执行。真实的 CR3、异常返回和用户态切换需要启动验证。

[返回会话导航](../SESSIONS.md)
