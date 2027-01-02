# Process · 任务创建、复制和退出

[会话 07](../../SESSIONS.md) · [任务结构](../../include/process.h) · [调度器](../sched/README.md) · [用户地址空间](../../mm/README.md)

## 首个任务如何启动

[process.c](process.c) 的 `init_task()` 准备内核地址空间和 [PID 分配器](pid.c)，建立 PID 0 的 idle 和 PID 1 的 init。idle 是没有普通任务可选时的后备任务，init 经 `task_start()` 加入就绪队列。首次调度前 `current` 指向引导用的临时任务，它不会作为普通任务重新入队。

内核任务从 `create_kernel_task()` 和 `task_start()` 跟读。关注任务页中的控制块、内核栈和 `task_context_t` 如何共享空间。检查任务是否在队列里时，区分全局任务链表的 `all_tasks_node` 和就绪链表的 `ready_node`。

## 跟踪 fork 的资源所有权

| 阶段 | [do_fork()](fork.c) 做了什么 | 检查点 |
|---|---|---|
| 创建骨架 | 分配 PID 和任务页，复制父任务后重置私有字段和链表节点 | 子任务不能继承父任务的链表位置 |
| 继承文件 | 清空子任务文件槽，为每个已打开文件取得引用 | 同一打开文件共享偏移。失败时只关闭已取得的引用 |
| 建立地址空间 | 调用 `mm_create()` 和 `mm_copy()` | 检查部分失败时的释放路径和写时复制页引用 |
| 首次返回 | 复制用户返回帧，子任务保存的 EAX 为 0，首次切换进入 `fork_return` | 栈位置与[系统调用入口](../syscall/syscall_entry.S)一致，父任务得到子 PID |

## 退出与验证

`task_exit()` 关闭文件，切换到内核页目录后释放用户地址空间，记录退出码并进入 `TASK_ZOMBIE`。运行中的任务仍在使用自己的内核栈。后续需要由其他执行上下文回收僵尸任务的栈和 PID。当前没有完整的 `waitpid` 回收流程。

从仓库根目录使用 `clang '@compile_flags.txt' -fsyntax-only kernel/process/process.c kernel/process/fork.c kernel/process/pid.c` 检查 C 接口。用 `python -B fs/vfs/tests/run.py devices` 检查关联的文件引用语义。在 QEMU 中另行验证父子返回值、第一次调度和退出后的资源状态。
