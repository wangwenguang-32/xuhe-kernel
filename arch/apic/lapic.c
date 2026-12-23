#include "apic_internal.h"
#include <io_mapping.h>
#include <irqflags.h>

#define APIC_SVR_ENABLE (1U << 8)

uint64_t apic_read_msr(uint32_t msr)
{
	uint32_t low, high;

	__asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
	return ((uint64_t)high << 32) | low;
}

void apic_write_msr(uint32_t msr, uint64_t value)
{
	__asm__ volatile("wrmsr"
			 :
			 : "c"(msr), "a"((uint32_t)value),
			   "d"((uint32_t)(value >> 32))
			 : "memory");
}

int cpu_has_apic(void)
{
	uint32_t eax, ebx, ecx, edx;
	uint32_t required = (1U << 5) | (1U << 9);

	__asm__ volatile("cpuid"
			 : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
			 : "0"(1U), "2"(0U));
	return (edx & required) == required;
}

uint32_t lapic_read(uint32_t reg)
{
	if (!apic_state.lapic_address || (reg & 15U) || reg > LAPIC_TIMER_DIV_CFG)
		return 0;
	return readl((const volatile void *)(apic_state.lapic_address + reg));
}

void lapic_write(uint32_t reg, uint32_t value)
{
	if (!apic_state.lapic_address || (reg & 15U) || reg > LAPIC_TIMER_DIV_CFG)
		return;
	writel(value, (volatile void *)(apic_state.lapic_address + reg));
	/* Complete the MMIO write before returning to the caller. */
	(void)lapic_read(LAPIC_ID);
}

static int valid_lvt(uint32_t reg)
{
	switch (reg) {
	case LAPIC_LVT_TIMER:
	case LAPIC_LVT_LINT0:
	case LAPIC_LVT_LINT1:
		return 1;
	case LAPIC_LVT_ERROR:
		return apic_state.max_lvt >= 3;
	case LAPIC_LVT_PERF:
		return apic_state.max_lvt >= 4;
	case LAPIC_LVT_THERMAL:
		return apic_state.max_lvt >= 5;
	case LAPIC_LVT_CMCI:
		return apic_state.max_lvt >= 6;
	default:
		return 0;
	}
}

void lapic_initialize(uint8_t spurious_vector)
{
	static const uint32_t lvt_registers[] = {
		LAPIC_LVT_TIMER, LAPIC_LVT_LINT0, LAPIC_LVT_LINT1,
		LAPIC_LVT_ERROR, LAPIC_LVT_PERF,  LAPIC_LVT_THERMAL,
		LAPIC_LVT_CMCI};
	uint32_t i;

	for (i = 0; i < sizeof(lvt_registers) / sizeof(lvt_registers[0]); i++)
		if (valid_lvt(lvt_registers[i]))
			lapic_write(lvt_registers[i],
				    LAPIC_LVT_MASKED | spurious_vector);
	lapic_write(LAPIC_TIMER_INIT_CNT, 0);
	lapic_write(LAPIC_TPR, 0);
	lapic_write(LAPIC_SVR, spurious_vector | APIC_SVR_ENABLE);
}

void lapic_eoi(void)
{
	if (apic_state.ready)
		lapic_write(LAPIC_EOI, 0);
}

static int lapic_set_mask(uint32_t reg, int masked)
{
	uint32_t flags, value;

	if (!apic_state.ready || !valid_lvt(reg))
		return -1;
	flags = local_irq_save();
	value = lapic_read(reg);
	if (!masked && !apic_vector_valid(value & 0xffU)) {
		local_irq_restore(flags);
		return -1;
	}
	if (masked)
		value |= LAPIC_LVT_MASKED;
	else
		value &= ~LAPIC_LVT_MASKED;
	lapic_write(reg, value);
	local_irq_restore(flags);
	return 0;
}

int lapic_mask_interrupt(uint32_t reg)
{
	return lapic_set_mask(reg, 1);
}

int lapic_unmask_interrupt(uint32_t reg)
{
	return lapic_set_mask(reg, 0);
}
