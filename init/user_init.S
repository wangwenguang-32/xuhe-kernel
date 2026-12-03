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
3:  movl $SYS_XUHE_WAIT, %eax
    int $0x80
    jmp 3b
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
