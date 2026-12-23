#ifndef PROCESS_H
#define PROCESS_H

#include <stdint.h>
#include <list.h>
#include <paging.h>
#include <user_vm.h>

#define move_to_user_mode()                                                    \
	__asm__("movl $0xC0000000,%%eax\n\t"                                   \
		"pushl $0x23\n\t"                                              \
		"pushl %%eax\n\t"                                              \
		"pushfl\n\t"                                                   \
		"pushl $0x1B\n\t"                                              \
		"pushl $0x8048000\n\t"                                         \
		"iret\n\t" ::                                                  \
			: "ax")

/* 任务状态 */
typedef enum {
	TASK_UNUSED = 0,
	TASK_NEW,
	TASK_READY,
	TASK_RUNNING,
	TASK_INTERRUPTIBLE,
	TASK_UNINTERRUPTIBLE,
	TASK_ZOMBIE
} task_state_t;

/* 调度策略 */
typedef enum {
	SCHED_NORMAL = 0, /* 时间片轮转/完全公平等普通策略占位 */
	SCHED_FIFO,
	SCHED_RR,
	SCHED_IDLE
} sched_policy_t;

/* 线程标志（示例） */
enum task_flags {
	TASK_FLAG_KERNEL_THREAD = 1u << 0,
	TASK_FLAG_NEED_RESCHED = 1u << 1,
	TASK_FLAG_IN_SYSCALL = 1u << 2,
	TASK_FLAG_TRACED = 1u << 3,
	TASK_FLAG_FPU_USED = 1u << 4,
};

typedef struct kernel_stack {
	uint32_t esp0;
	uint16_t ss0;
} kernel_stack_t;

/* 亲和性 */
typedef struct cpu_affinity {
	uint32_t allowed_mask; /* 简化为32路 CPU mask */
	uint8_t preferred_cpu; /* 迁移时优选 CPU */
} cpu_affinity_t;

/* 信号（非常简化的占位） */
typedef struct signal_state {
	uint32_t pending;	   /* 位图：挂起的信号 */
	uint32_t blocked;	   /* 位图：被屏蔽的信号 */
	void (*handlers[32])(int); /* 处理函数表 */
} signal_state_t;

/* 命名/可观测 */
#define TASK_NAME_LEN 16

struct i387_struct {
	long cwd;
	long swd;
	long twd;
	long fip;
	long fcs;
	long foo;
	long fos;
	long st_space[20];
};

struct tss_struct {
	long back_link;
	long esp0;
	long ss0;
	long esp1;
	long ss1;
	long esp2;
	long ss2;
	long cr3;
	long eip;
	long eflags;
	long eax, ecx, edx, ebx;
	long esp;
	long ebp;
	long esi;
	long edi;
	long es;
	long cs;
	long ss;
	long ds;
	long fs;
	long gs;
	long ldt;
	long trace_bitmap;
	struct i387_struct i387;
};

typedef struct {
	uint32_t edi;
	uint32_t esi;
	uint32_t ebx;
	uint32_t ebp;
	uint32_t eip;
} task_context_t;

typedef void (*task_entry_t)(void *argument);

#define TASK_MAX_FILES 16U
struct vfs_file;

typedef struct task_struct {
	/* 标识 */
	int32_t pid;
	int32_t ppid; /* 父进程 ID */
	char comm[TASK_NAME_LEN];

	/* 状态/标志 */
	volatile task_state_t state;
	uint32_t flags;

	/* 调度相关 */
	sched_policy_t policy;
	int32_t static_prio;  /* 静态优先级 */
	int32_t dynamic_prio; /* 动态优先级/权重 */
	uint32_t time_slice;  /* 剩余时间片 */
	uint64_t vruntime;    /* CFS 类算法的虚拟运行时间占位 */
	uint64_t deadline_ns; /* 软实时/EDF 占位 */

	list_node_t ready_node;	    /* 运行队列节点 */
	list_node_t all_tasks_node; /* 全局任务链表节点 */
	list_node_t sibling_node;   /* 子进程链表节点 */
	list_node_t block_node;	    /* 等待队列节点 */
	list_node_t sleep_node;	    /*睡眠队列节点*/

	uint32_t sleep_ticks;

	/* 亲和性与负载均衡 */
	cpu_affinity_t affinity;
	uint8_t on_cpu; /* 正在哪个 CPU 上运行（逻辑 ID） */

	task_context_t *context;
	struct vfs_file *files[TASK_MAX_FILES];
	task_entry_t entry;
	void *entry_argument;

	/* 地址空间/内存管理 */
	/* Last user ESP, captured on syscall entry for user-copy stack growth. */
	uint32_t user_stack_pointer;
	struct mm_struct *mm; /* 进程地址空间（线程共享） */
	// struct mm_struct *active_mm;      /* 内核线程使用的活跃
	// mm（通常借用） */

	/* 同步/等待 */
	// struct wait_queue *wait_queue;    /* 简化版本等待队列指针 */
	int32_t exit_code; /* 退出码/等待返回值 */

	/* 信号 */
	signal_state_t sig;

	/* 统计/度量 */
	uint64_t start_time_ns;	    /* 创建时间 */
	uint64_t last_run_start_ns; /* 最近一次开始运行时间戳 */

} task_t;

extern task_t *current;
extern task_t *init_task0;
extern task_t *init_process;
int init_task(void);
int task_wake(task_t *task);
int do_fork(const uint32_t *frame);
void task_exit(int32_t status) __attribute__((noreturn));
/* Create a suspended TASK_NEW kernel task; start only after caller setup. */
task_t *create_kernel_task(const char *name, task_entry_t entry,
			   void *argument);
int task_start(task_t *task);
/* Only an unstarted, kernel-address-space task may be discarded. */
int task_discard(task_t *task);

extern struct list_head ready_task_head;
extern struct list_head all_task_head;
extern struct list_head block_task_head;
extern struct list_head sleep_task_head;

#define PROCESS_TIME_SLICE 5

#endif