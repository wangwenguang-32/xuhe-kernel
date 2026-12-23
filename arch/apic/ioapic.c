#include "apic_internal.h"
#include <io_mapping.h>
#include <irqflags.h>

#define IOAPIC_ACTIVE_LOW (1U << 13)
#define IOAPIC_LEVEL_TRIGGERED (1U << 15)

uint32_t ioapic_read(uint8_t reg)
{
	uint32_t flags, value;

	if (!apic_state.ioapic_address)
		return 0;
	flags = local_irq_save();
	writel(reg, (volatile void *)(apic_state.ioapic_address + IOAPIC_REGSEL));
	value = readl((const volatile void *)(apic_state.ioapic_address + IOAPIC_WINDOW));
	local_irq_restore(flags);
	return value;
}

void ioapic_write(uint8_t reg, uint32_t value)
{
	uint32_t flags;

	if (!apic_state.ioapic_address)
		return;
	flags = local_irq_save();
	writel(reg, (volatile void *)(apic_state.ioapic_address + IOAPIC_REGSEL));
	writel(value, (volatile void *)(apic_state.ioapic_address + IOAPIC_WINDOW));
	(void)readl((const volatile void *)(apic_state.ioapic_address + IOAPIC_WINDOW));
	local_irq_restore(flags);
}

void ioapic_set_route(uint32_t irq, uint8_t vector, int level_triggered,
			     int active_low)
{
	uint8_t reg = IOAPIC_REG_REDTBL + irq * 2;
	uint32_t low = vector | IOAPIC_MASKED;

	if (active_low)
		low |= IOAPIC_ACTIVE_LOW;
	if (level_triggered)
		low |= IOAPIC_LEVEL_TRIGGERED;
	ioapic_write(reg, ioapic_read(reg) | IOAPIC_MASKED);
	ioapic_write(reg + 1, (uint32_t)apic_state.boot_apic_id << 24);
	ioapic_write(reg, low);
	apic_state.routed[irq] = 1;
}

int ioapic_configure_irq(uint32_t irq, uint8_t vector, int level_triggered,
			 int active_low)
{
	uint32_t flags;

	if (!apic_state.ready || irq >= apic_state.ioapic_inputs || !apic_vector_valid(vector) ||
	    (level_triggered != 0 && level_triggered != 1) ||
	    (active_low != 0 && active_low != 1))
		return -1;
	flags = local_irq_save();
	ioapic_set_route(irq, vector, level_triggered, active_low);
	local_irq_restore(flags);
	return 0;
}

static int ioapic_set_mask(uint32_t irq, int masked)
{
	uint32_t flags, value;
	uint8_t reg;

	if (!apic_state.ready || irq >= apic_state.ioapic_inputs || (!masked && !apic_state.routed[irq]))
		return -1;
	flags = local_irq_save();
	reg = IOAPIC_REG_REDTBL + irq * 2;
	value = ioapic_read(reg);
	if (masked)
		value |= IOAPIC_MASKED;
	else
		value &= ~IOAPIC_MASKED;
	ioapic_write(reg, value);
	local_irq_restore(flags);
	return 0;
}

int ioapic_mask_interrupt(uint32_t irq)
{
	return ioapic_set_mask(irq, 1);
}

int ioapic_unmask_interrupt(uint32_t irq)
{
	return ioapic_set_mask(irq, 0);
}
