# Scheduler · 单核时间片轮转

[会话 08](../../SESSIONS.md) · [任务与状态](../process/README.md) · [调度接口](../../include/scheduler.h) · [APIC](../../arch/apic/README.md)

## 从一次时间片耗尽开始

1. [scheduler_tick()](scheduler.c) 只对运行中的当前任务扣减时间片。耗尽时调用 `schedule()`，主动让出 CPU 的系统调用也可以直接进入调度器。
2. 有就绪任务时取队首。原任务仍在运行且不是 idle 时，将其放到队尾。如果原任务已休眠或退出，它不会被重新入队。
3. 就绪队列为空时，仍能运行的普通任务获得新时间片继续执行。否则选择 idle。idle 不占普通就绪队列的位置。
4. 选中不同任务后，更新状态、时间片和 TSS 的内核栈。页目录发生变化才重载 CR3。更新 `current` 后进入 [swtch()](context_switch.S)。

## 读懂切换后的返回

假设 A 正在运行，B 和 C 在队列中。A 时间片耗尽后，B 开始运行，队列变为 C、A。此时 A 的 `schedule()` 尚未执行到恢复中断的语句。等 A 再次被选中，它才在自己的栈上继续执行。

汇编保存并恢复的布局要与 [task_context_t](../../include/process.h) 一致。栈中依次为 EDI、ESI、EBX、EBP 和返回 EIP。新任务第一次进入时，返回地址来自创建代码准备的上下文。`on_cpu` 记录 CPU 编号，单核环境下为 0。

## 验证与限制

`python -B arch/apic/test_apic.py` 使用模拟环境检查定时器和调度边界。实际栈切换、TSS、CR3 与中断返回仍需 QEMU 验证。建议分别检查只有一个可运行任务、两个任务轮转，以及当前任务阻塞后切换到 idle 的情况。现有策略面向单核，尚无跨 CPU 就绪队列同步。
