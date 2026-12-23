#include <syscall.h>
# Position-independent user program copied into a read-only user page.
.section .rodata.user_init,"a",@progbits
.code32
.global user_init_start, user_init_end
user_init_start:
    call 1f
1:  popl %esi
	leal (entry_message-1b)(%esi), %eax
	pushl %eax
	call user_print
	addl $4, %esp
    leal (terminal_path-1b)(%esi), %ebx
    movl $2, %ecx                  # VFS_WRITE
    movl $SYS_OPEN, %eax                  # SYS_OPEN
    int $0x80
    testl %eax, %eax
    js 3f
    movl %eax, %edi                # saved descriptor
    movl %edi, %ebx
    leal (message-1b)(%esi), %ecx
    movl $(message_end-message), %edx
    movl $SYS_WRITE, %eax                  # SYS_WRITE
    int $0x80
    movl %edi, %ebx
    movl $SYS_CLOSE, %eax                  # SYS_CLOSE
    int $0x80
# Exercise real user faults: brk reserves two pages without allocating RAM.
3:
	movl $SYS_BRK, %eax
	xorl %ebx, %ebx
	int $0x80
	movl %eax, %ebp                # Original byte break.
	leal 8192(%eax), %ebx
	movl %ebx, %edi
	movl $SYS_BRK, %eax
	int $0x80
	cmpl %edi, %eax
	jne .Lmemory_failed
	cmpb $0, 4096(%ebp)            # Read fault must supply a zeroed page.
	jne .Lmemory_cleanup_failed
	movb $0x4f, 4094(%ebp)         # Write fault on the other new page.
	movb $0x4b, 4095(%ebp)
	movb $0x0a, 4096(%ebp)
	leal 4094(%ebp), %ebx          # Kernel user-copy spans two user pages.
	movl $3, %ecx
	movl $SYS_XUHE_CONSOLE_WRITE, %eax
	int $0x80
	cmpl $3, %eax
	jne .Lmemory_cleanup_failed
	movl %ebp, %ebx
	movl $SYS_BRK, %eax
	int $0x80
	cmpl %ebp, %eax
	jne .Lmemory_failed
	leal (memory_message-1b)(%esi), %eax
	jmp .Lmemory_print
.Lmemory_cleanup_failed:
	movl %ebp, %ebx
	movl $SYS_BRK, %eax
	int $0x80
.Lmemory_failed:
	leal (memory_failure-1b)(%esi), %eax
.Lmemory_print:
	pushl %eax
	call user_print
	addl $4, %esp
	call user_stack_test
	testl %eax, %eax
	jnz .Lstack_failed
	leal (stack_message-1b)(%esi), %eax
	jmp .Lstack_print
.Lstack_failed:
	leal (stack_failure-1b)(%esi), %eax
.Lstack_print:
	pushl %eax
	call user_print
	addl $4, %esp
.Lwait:
	movl $SYS_XUHE_WAIT, %eax
	int $0x80
	jmp .Lwait
# Grow by three pages after reserving locals with SUB ESP. Intermediate
# untouched pages remain absent until accessed. Restore ESP before returning.
user_stack_test:
	pushl %ebp
	movl %esp, %ebp
	subl $12288, %esp
	cmpb $0, (%esp)
	jne .Lstack_test_failed
	movl $0x5354414b, (%esp)
	cmpb $0, 4096(%esp)
	jne .Lstack_test_failed
	movl $0x12345678, 4096(%esp)
	cmpb $0, 8192(%esp)
	jne .Lstack_test_failed
	movl $0x87654321, 8192(%esp)
	cmpl $0x5354414b, (%esp)
	jne .Lstack_test_failed
	xorl %eax, %eax
	jmp .Lstack_test_return
.Lstack_test_failed:
	movl $-1, %eax
.Lstack_test_return:
	movl %ebp, %esp
	popl %ebp
	ret
# i386 cdecl: int user_print(const char *text).
# Returns bytes written or a negative error; EBX/ESI/EDI/EBP preserved.
user_print:
	pushl %ebx
	movl 8(%esp), %ebx
	xorl %ecx, %ecx
.Lprint_length:
	cmpl $4096, %ecx
	jae .Lprint_too_long
	cmpb $0, (%ebx,%ecx)
	je .Lprint_write
	incl %ecx
	jmp .Lprint_length
.Lprint_write:
	movl $SYS_XUHE_CONSOLE_WRITE, %eax
	int $0x80
	popl %ebx
	ret
.Lprint_too_long:
	movl $-22, %eax
	popl %ebx
	ret
entry_message:
	.asciz "[user init] user_print reached ring 3 (no VFS).\n"
terminal_path:
    .asciz "/dev/tty0"
message:
    .ascii "[user init] VFS open/write/close from ring 3.\n"
message_end:
memory_message:
	.asciz "[user init] brk/demand paging passed.\n"
memory_failure:
	.asciz "[user init] brk/demand paging FAILED.\n"
stack_message:
	.asciz "[user init] stack growth passed.\n"
stack_failure:
	.asciz "[user init] stack growth FAILED.\n"
user_init_end:

.section .text
.global enter_user_init
.type enter_user_init,@function
enter_user_init:
    cli
    movw $0x23, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    pushl $0x23
    pushl $0xbffffff0
    pushl $0x202
    pushl $0x1b
    pushl $0x08048000
    iret
