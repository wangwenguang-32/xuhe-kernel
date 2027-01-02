# Memory Management · 内存管理

[会话 03](../SESSIONS.md) · [启动代码](../init/main.c) · [内存接口](../include/memory.h)

本项目使用 32 位非 PAE 分页。阅读一个地址时，先确认它是物理地址、内核虚拟地址还是当前进程的用户虚拟地址。

## 初始化顺序

从 [memory_init()](memory_init.c) 开始。它依次建立启动期资源描述、页表和物理页分配器，销毁启动期分配器后初始化 I/O 映射、高端页映射和内核堆。成功进入 `MEMORY_READY`，失败记录具体阶段并进入 `MEMORY_FAILED`。

| 需要解决的问题 | 先读的实现 | 检查重点 |
|---|---|---|
| 物理页从哪里来 | [bootmem.c](bootmem.c)、[physical_memory.c](physical_memory.c)、[buddy.c](buddy.c) | 可管理范围、保留页、分配阶数与分区 |
| 哪些地址能直接访问 | [direct_map.c](direct_map.c)、[paging.c](paging.c)、[highmem.c](highmem.c) | 直接映射范围，临时映射和解除映射的配对 |
| 内核对象如何分配 | [heap.c](heap.c)、[slab.c](slab.c)、[vmalloc.c](vmalloc.c) | 缓存寿命、对象归属、虚拟连续和物理连续的区别 |
| 设备如何访问内存 | [io_mapping.c](io_mapping.c)、[dma.c](dma.c) | 寄存器映射与 DMA 地址的用途 |
| 用户页为何触发缺页 | [user_vm.c](user_vm.c)、[page_fault.c](../kernel/fault/page_fault.c) | VMA 权限、按需分配、栈增长和写时复制 |

## 两条用户页解析路径

CPU 触发用户缺页时，`do_page_fault()` 把故障地址、错误码和用户栈指针交给 `vm_handle_fault()`。它区分缺页和保护错误，已存在页面的保护错误只允许符合条件的写时复制进入恢复路径。成功返回后由异常返回重试原指令。

系统调用主动拷贝数据时，[file_syscalls.c](../kernel/syscall/file_syscalls.c) 调用 `vm_resolve_user_page()`，按访问方向检查权限，再逐页映射复制。两条路径都进入 `resolve_page()`。修改时应同时检查跨页缓冲区、栈边界以及 [fork](../kernel/process/fork.c) 后首次写入。

## 验证与限制

在 PowerShell 的仓库根目录可先做目标平台语法检查。

```powershell
clang '@compile_flags.txt' -fsyntax-only mm/memory_init.c mm/user_vm.c kernel/fault/page_fault.c
```

语法检查不执行页表切换。实际验证需按[项目构建说明](../README.md)启动内核，核对内存分区与 Slab 就绪日志，再验证合法栈增长、越界访问和父子进程首次写入的隔离。仓库当前没有独立的栈增长主机测试脚本。
