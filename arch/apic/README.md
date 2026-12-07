# APIC 初始化与使用

The APIC implementation stays in arch/apic and targets UP xAPIC with one
IOAPIC at the default physical address. MADT overrides, multiple IOAPICs,
processor topology, NMI routing and x2APIC remain unsupported.

| File | Responsibility |
| --- | --- |
| init.c | Boot defaults, vector validation, PIC shutdown, init/rollback |
| lapic.c | CPU/MSR access, LAPIC MMIO, LVT setup/masks and EOI |
| ioapic.c | Indirect registers, input routes and mask updates |
| lapic_timer.c | Timer setup/stop/calibration and IRQ-to-scheduler handoff |
| apic_internal.h | Private shared controller state and coordination helpers |

Public interfaces remain in include/apic.h. The controller state becomes ready
only after initialization succeeds; repeated initialization and failure cleanup
retain their previous behavior. The timer assembly entry and public handler
name remain unchanged.

## 初始化

在 IDT、内存管理和 IO 映射初始化后调用：

```c
if (apic_init_default())
	boot_failure("APIC initialization");
```

启动默认值分别在 `init.c` 和 `lapic_timer.c` 顶部通过宏定义：

- APIC：伪中断向量 0xff，外部 IRQ 向量基址 0x20。
- 定时器：向量 0x20，初始计数 0x10000，分频 128。

`main()` 调用 `apic_init_default()` 和 `lapic_timer_init_default()`。
原有带参数接口保留，供需要显式配置的调用方使用。修改默认向量时，必须
同时检查 IDT 中的定时器、键盘入口及其他中断源的向量分配。

成功返回 0，失败返回 -1，并保持调用前的中断使能状态。相同参数重复调用
不会重置正在工作的控制器；已经初始化后，不允许直接更换向量配置。
本地 APIC 物理地址从 IA32_APIC_BASE 获取，IOAPIC 暂使用 0xfec00000。
两者通过 `iomap()` 创建内核 MMIO 映射，不再依赖恒等映射。

初始化包括 CPU/MSR 能力检查、向量校验、硬件版本检查、映射失败清理、
屏蔽本地 LVT、停止定时器、设置 TPR/SVR、屏蔽 IOAPIC 输入及旧 PIC。
已处于 x2APIC 模式、APIC 物理地址高于 4 GiB 等不支持的配置会返回失败；
不会尝试直接清除 x2APIC 位切回 xAPIC。

伪中断向量安装专用汇编入口，直接 `iret`，不发送 EOI。
普通设备中断和定时器中断仍需要在处理中发送 EOI。

## 外部中断

初始化为 ISA IRQ 0～15 建立 `vector_base + irq` 路由，默认高电平有效、
边沿触发、目标为启动 CPU，所有路由保持屏蔽。此处 IRQ 就是 IOAPIC 输入
引脚，不能解释为任意平台的 GSI 或带 MADT 覆盖的 ISA IRQ。

可用 `ioapic_configure_irq()` 更改向量、触发方式和极性；它返回后路由仍
保持屏蔽。先安装对应 IDT 处理入口，再调用 `ioapic_unmask_interrupt()`。
未配置的输入不能解除屏蔽，越界输入会返回 -1，避免选择寄存器索引回绕。
路由更新先屏蔽低半部，再写目标高半部，最后写保持屏蔽的新低半部。

调用方负责协调向量分配，不能让无关的中断源共用同一个向量。
当前启动流程用 0x20 作为 LAPIC 定时器向量、0x21 作为键盘向量，IOAPIC
IRQ0 保持屏蔽。若以后启用 PIT，需要先为它安排独立的向量和处理函数。
0x80 保留给系统调用，伪中断向量也不能用于普通设备。

IOAPIC 的寄存器选择与窗口访问，以及路由的读改写，使用单核中断保护。
将来支持 SMP 时，需要替换为带中断保护的自旋锁。

## 本地定时器

`lapic_timer_init_periodic()` 检查向量、计数和分频参数，成功返回 0。
支持分频 1、2、4、8、16、32、64、128；非法分频不会静默回退。
重新设置前先屏蔽并停止旧计数器，再写入分频、周期模式和初值。

`lapic_timer_calibrate_frequency()` 通过 RTC 秒边界估算分频后的计数频率，
失败返回 0。它只接受已停止的定时器，校准期间保持 LVT 屏蔽，不发送校准
中断；结束后恢复原来的 LVT/分频设置，定时器仍停止。RTC 轮询有次数上限，
这是启动阶段的粗略估算，不是精密时钟源。main 目前仍使用固定初始计数。

## 硬件参考

- [Intel 软件开发者手册，Volume 3A，APIC 章节](https://www.intel.com/content/dam/www/public/us/en/documents/manuals/64-ia-32-architectures-software-developer-vol-3a-part-1-manual.pdf)
- [Intel Simics IOAPIC 寄存器说明](https://intel.github.io/simics/docs/rm-base/rm-class-io-apic.html)

## Scheduler boundary and verification

The timer handler sends lapic_eoi() before calling scheduler_tick(), because
that call may switch to another task. Scheduler tick policy now belongs to
kernel/sched/scheduler.c: it checks the running task, decrements its time slice
and invokes schedule() at expiry. It preserves the caller's interrupt state.
The APIC timer file no longer reads task fields or owns scheduling policy.

    python arch/apic/test_apic.py

The test interprets the actual init/LAPIC/IOAPIC/timer and scheduler_tick C
functions with simulated CPU/MSR/MMIO/IRQ operations. It covers invalid vectors,
init failures/rollback, PIC/route setup, masks, timer divisors/stop, task states,
and EOI ordering before scheduling. It does not exercise physical hardware,
real context switching or calibration timing. clangd parsing of all five
changed C files also completed without errors. No kernel build was performed.
