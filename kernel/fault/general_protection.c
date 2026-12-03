#include <printf.h>
#include <process.h>
#include <stdint.h>
#include <apic.h>
#include <interrupts.h>
#include <io.h>

/* The shared error_code assembly entry passes the CPU return frame second. */
void do_general_protection(uint32_t error_code, const uint32_t *frame)
{
	struct {
		uint16_t limit;
		uint32_t base;
	} __attribute__((packed)) gdtr, idtr;
	uint32_t cr3;
	uint16_t tr;

	__asm__ volatile("cli" ::: "memory");
	__asm__ volatile("movl %%cr3, %0" : "=r"(cr3));
	__asm__ volatile("sgdt %0" : "=m"(gdtr));
	__asm__ volatile("sidt %0" : "=m"(idtr));
	__asm__ volatile("str %0" : "=r"(tr));
	printf("\n[GENERAL PROTECTION] error=0x%x CR3=0x%x\n",
	       error_code, cr3);
	printf("EIP=0x%x CS=0x%x EFLAGS=0x%x pid=%d\n",
	       frame[0], frame[1], frame[2], current ? current->pid : -1);
	printf("EXT=%u IDT=%u TI=%u selector_index=%u\n",
	       error_code & 1U, (error_code >> 1) & 1U,
	       (error_code >> 2) & 1U, error_code >> 3);
	printf("GDTR base=0x%x limit=0x%x IDTR base=0x%x limit=0x%x TR=0x%x\n",
	       gdtr.base, gdtr.limit, idtr.base, idtr.limit, tr);
	printf("LAPIC timer=0x%x ISR[0]=0x%x ISR[1]=0x%x\n",
	       lapic_read(LAPIC_LVT_TIMER), lapic_read(0x100),
	       lapic_read(0x110));
	printf("PIC masks=0x%x/0x%x\n", inb(PIC1_DAT), inb(PIC2_DAT));
	if (idtr.limit >= 0x20 * 8 + 7) {
		const volatile uint32_t *gates = (const void *)idtr.base;
		uint32_t low = gates[0x20 * 2];
		uint32_t high = gates[0x20 * 2 + 1];
		uint32_t handler = (low & 0xffffU) | (high & 0xffff0000U);

		printf("IDT[20] handler=0x%x expected=0x%x gate=%x:%x\n",
		       handler, (uint32_t)timer_interrupt, high, low);
	}
	if ((frame[1] & 3U) == 3U)
		printf("User ESP=0x%x SS=0x%x\n", frame[3], frame[4]);
	for (;;)
		__asm__ volatile("hlt");
}
