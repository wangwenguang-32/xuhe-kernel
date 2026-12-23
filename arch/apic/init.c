#include "apic_internal.h"
#include <gdt.h>
#include <interrupts.h>
#include <io.h>
#include <io_mapping.h>
#include <irqflags.h>

#define APIC_DEFAULT_SPURIOUS_VECTOR 0xffU
#define APIC_DEFAULT_IRQ_VECTOR_BASE 0x20U

struct apic_state apic_state;

int apic_is_ready(void)
{
	return apic_state.ready;
}

int apic_vector_valid(uint8_t vector)
{
	return vector >= APIC_MIN_VECTOR && vector != APIC_SYSCALL_VECTOR &&
	       vector != apic_state.spurious_irq_vector;
}

static void pic_write(uint16_t port, uint8_t value)
{
	outb(port, value);
	/* Give the cascaded legacy PICs time to consume each initialization word. */
	outb(0x80, 0);
}

static void pic_disable(void)
{
	pic_write(PIC1_DAT, 0xff);
	pic_write(PIC2_DAT, 0xff);
	/* Reset firmware PIC state and move legacy vectors out of exception space. */
	pic_write(PIC1_CMD, 0x11);
	pic_write(PIC2_CMD, 0x11);
	pic_write(PIC1_DAT, 0x20);
	pic_write(PIC2_DAT, 0x28);
	pic_write(PIC1_DAT, 0x04);
	pic_write(PIC2_DAT, 0x02);
	pic_write(PIC1_DAT, 0x01);
	pic_write(PIC2_DAT, 0x01);
	pic_write(PIC1_DAT, 0xff);
	pic_write(PIC2_DAT, 0xff);
}

int apic_init_default(void)
{
	return apic_init(APIC_DEFAULT_SPURIOUS_VECTOR,
			 APIC_DEFAULT_IRQ_VECTOR_BASE);
}

int apic_init(uint8_t spurious_vector, uint8_t ext_irq_vector_base)
{
	uint32_t flags, physical, version, irq;
	uint64_t original_base;
	int enabled_here = 0;

	/* The low four spurious-vector bits must be ones on older LAPICs. */
	if (spurious_vector < APIC_MIN_VECTOR ||
	    (spurious_vector & 15U) != 15U ||
	    ext_irq_vector_base < APIC_MIN_VECTOR ||
	    (uint32_t)ext_irq_vector_base + ISA_IRQ_COUNT > 256U)
		return -1;
	for (irq = 0; irq < ISA_IRQ_COUNT; irq++) {
		uint32_t vector = ext_irq_vector_base + irq;

		if (vector == spurious_vector || vector == APIC_SYSCALL_VECTOR)
			return -1;
	}
	flags = local_irq_save();
	if (apic_state.ready) {
		int result = -1;

		if (spurious_vector == apic_state.spurious_irq_vector &&
		    ext_irq_vector_base == apic_state.legacy_vector_base)
			result = 0;

		local_irq_restore(flags);
		return result;
	}
	if (!cpu_has_apic())
		goto failed;
	original_base = apic_read_msr(IA32_APIC_BASE_MSR);
	/* Do not attempt an invalid direct x2APIC-to-xAPIC transition. */
	if ((original_base & IA32_X2APIC_ENABLE) ||
	    (original_base & 0x0000000f00000000ULL))
		goto failed;
	physical = (uint32_t)original_base & ~4095U;
	if (!physical || physical == IOAPIC_DEFAULT_PHYS)
		goto failed;
	apic_state.lapic_address = iomap(physical, APIC_MMIO_SIZE);
	if (!apic_state.lapic_address)
		goto failed;
	apic_state.ioapic_address = iomap(IOAPIC_DEFAULT_PHYS, APIC_MMIO_SIZE);
	if (!apic_state.ioapic_address)
		goto unmap;
	version = ioapic_read(IOAPIC_REG_VER);
	apic_state.ioapic_inputs = ((version >> 16) & 0xffU) + 1;
	if (!version || version == UINT32_MAX ||
	    apic_state.ioapic_inputs < ISA_IRQ_COUNT || apic_state.ioapic_inputs > IOAPIC_MAX_INPUTS)
		goto unmap;
	if (!(original_base & IA32_APIC_BASE_ENABLE)) {
		apic_write_msr(IA32_APIC_BASE_MSR,
			       original_base | IA32_APIC_BASE_ENABLE);
		enabled_here = 1;
	}
	version = lapic_read(LAPIC_VERSION);
	apic_state.max_lvt = (version >> 16) & 0xffU;
	if (!version || version == UINT32_MAX || (version & 0xffU) < 0x10U ||
	    apic_state.max_lvt < 3)
		goto restore;
	apic_state.boot_apic_id = lapic_read(LAPIC_ID) >> 24;
	_set_idt_entry(spurious_vector, SEG_KERNEL_CODE,
		       apic_spurious_interrupt, 0);
	/* Quiesce legacy IRQ delivery before masking the firmware ExtINT LINT.
	 * Doing this after LINT0 is masked can leave a stale CPU IRQ request.
	 */
	pic_disable();
	lapic_initialize(spurious_vector);
	for (irq = 0; irq < apic_state.ioapic_inputs; irq++) {
		uint8_t reg = IOAPIC_REG_REDTBL + irq * 2;

		ioapic_write(reg, ioapic_read(reg) | IOAPIC_MASKED);
		apic_state.routed[irq] = 0;
	}
	for (irq = 0; irq < ISA_IRQ_COUNT; irq++)
		ioapic_set_route(irq, ext_irq_vector_base + irq, 0, 0);
	apic_state.spurious_irq_vector = spurious_vector;
	apic_state.legacy_vector_base = ext_irq_vector_base;
	apic_state.ready = 1;
	local_irq_restore(flags);
	return 0;
restore:
	if (enabled_here)
		apic_write_msr(IA32_APIC_BASE_MSR, original_base);
unmap:
	if (apic_state.ioapic_address)
		iounmap(apic_state.ioapic_address);
	if (apic_state.lapic_address)
		iounmap(apic_state.lapic_address);
	apic_state.ioapic_address = 0;
	apic_state.lapic_address = 0;
	apic_state.ioapic_inputs = 0;
	apic_state.max_lvt = 0;
failed:
	local_irq_restore(flags);
	return -1;
}
