#include <interrupts.h>
#include <printf.h>
#include <io.h>
#include <sections.h>
#include <gdt.h>
#include <kernel.h>

#define IDT_ENTRY 256

unsigned long long _idt[IDT_ENTRY] BOOT_DATA;
unsigned short _idt_limit = sizeof(_idt) - 1;

void _set_idt_entry(unsigned int vector, unsigned short seg_selector,
		    void (*isr)(void), unsigned char dpl)
{
	uint32_t offset = (uint32_t)isr;
	/* .boot.data symbols are physical; use the same high alias as IDTR. */
	uint64_t *table = (void *)((uint32_t)_idt + KERNEL_VIRT_BASE);
	uint64_t entry;

	if (vector >= IDT_ENTRY || dpl > 3 || !isr)
		return;
	entry = (uint64_t)((offset & 0xffff0000U) | IDT_ATTR(dpl)) << 32;
	entry |= (uint32_t)seg_selector << 16;
	entry |= offset & 0xffffU;
	/* Callers install gates with local interrupts disabled. */
	table[vector] = entry;
}
void do_peserved_0()
{
	//printf("aaa\n");
	while (1)
		;
}

void do_about_double()
{
	printf("double_fault\n");
	while (1)
		;
}

void cli()
{
	uint32_t eflags;

	__asm__ __volatile__("cli");
}

void sti()
{
	__asm__ __volatile__("sti");
}

void idt_init(void)
{
	_set_idt_entry(FAULT_DIVISION_ERROR, SEG_KERNEL_CODE, division_error,
		       0);
	_set_idt_entry(ABORT_DOUBLE_FAULT, SEG_KERNEL_CODE, about_double, 0);
	_set_idt_entry(FAULT_PESERVED_0, SEG_KERNEL_CODE, peserved_0, 0);
	_set_idt_entry(FAULT_GRNERAL_PROTECTION, SEG_KERNEL_CODE,
		       general_protection, 0);
	_set_idt_entry(FAULT_PAGE_FAULT, SEG_KERNEL_CODE, page_fault, 0);
	_set_idt_entry(0x20, SEG_KERNEL_CODE, timer_interrupt, 0);
	_set_idt_entry(0x21, SEG_KERNEL_CODE, keyboard_isr, 0);
	_set_idt_entry(0x80, SEG_KERNEL_CODE, system_call, 3);

	/* The boot caller enables interrupts after all handlers are ready. */
}
