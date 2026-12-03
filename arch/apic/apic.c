#include <apic.h>
#include <gdt.h>
#include <interrupts.h>
#include <io.h>
#include <io_mapping.h>
#include <mm_lock.h>

#define APIC_DEFAULT_SPURIOUS_VECTOR 0xffU
#define APIC_DEFAULT_IRQ_VECTOR_BASE 0x20U

#define APIC_MMIO_SIZE 4096U
#define APIC_MIN_VECTOR 0x20U
#define APIC_SYSCALL_VECTOR 0x80U
#define APIC_SVR_ENABLE (1U << 8)
#define IOAPIC_MASKED (1U << 16)
#define IOAPIC_ACTIVE_LOW (1U << 13)
#define IOAPIC_LEVEL_TRIGGERED (1U << 15)
#define IOAPIC_MAX_INPUTS ((256U - IOAPIC_REG_REDTBL) / 2)
#define ISA_IRQ_COUNT 16U

/* Single CPU and a single IOAPIC; selector accesses use IRQ exclusion. */
static uint32_t lapic_address;
static uint32_t ioapic_address;
static uint32_t ioapic_inputs;
static uint32_t max_lvt;
static uint8_t boot_apic_id;
static uint8_t spurious_irq_vector;
static uint8_t legacy_vector_base;
static uint8_t routed[IOAPIC_MAX_INPUTS];
static int ready;

static uint64_t apic_read_msr(uint32_t msr)
{
	uint32_t low, high;

	__asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
	return ((uint64_t)high << 32) | low;
}

static void apic_write_msr(uint32_t msr, uint64_t value)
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

int apic_is_ready(void)
{
	return ready;
}

uint32_t lapic_read(uint32_t reg)
{
	if (!lapic_address || (reg & 15U) || reg > LAPIC_TIMER_DIV_CFG)
		return 0;
	return readl((const volatile void *)(lapic_address + reg));
}

void lapic_write(uint32_t reg, uint32_t value)
{
	if (!lapic_address || (reg & 15U) || reg > LAPIC_TIMER_DIV_CFG)
		return;
	writel(value, (volatile void *)(lapic_address + reg));
	/* Complete the MMIO write before returning to the caller. */
	(void)lapic_read(LAPIC_ID);
}

uint32_t ioapic_read(uint8_t reg)
{
	uint32_t flags, value;

	if (!ioapic_address)
		return 0;
	flags = mm_irq_save();
	writel(reg, (volatile void *)(ioapic_address + IOAPIC_REGSEL));
	value = readl((const volatile void *)(ioapic_address + IOAPIC_WINDOW));
	mm_irq_restore(flags);
	return value;
}

void ioapic_write(uint8_t reg, uint32_t value)
{
	uint32_t flags;

	if (!ioapic_address)
		return;
	flags = mm_irq_save();
	writel(reg, (volatile void *)(ioapic_address + IOAPIC_REGSEL));
	writel(value, (volatile void *)(ioapic_address + IOAPIC_WINDOW));
	(void)readl((const volatile void *)(ioapic_address + IOAPIC_WINDOW));
	mm_irq_restore(flags);
}

static int valid_vector(uint8_t vector)
{
	return vector >= APIC_MIN_VECTOR && vector != APIC_SYSCALL_VECTOR &&
	       vector != spurious_irq_vector;
}

static int valid_lvt(uint32_t reg)
{
	switch (reg) {
	case LAPIC_LVT_TIMER:
	case LAPIC_LVT_LINT0:
	case LAPIC_LVT_LINT1:
		return 1;
	case LAPIC_LVT_ERROR:
		return max_lvt >= 3;
	case LAPIC_LVT_PERF:
		return max_lvt >= 4;
	case LAPIC_LVT_THERMAL:
		return max_lvt >= 5;
	case LAPIC_LVT_CMCI:
		return max_lvt >= 6;
	default:
		return 0;
	}
}

/* Keep a route masked throughout its two-register destination update. */
static void ioapic_set_route(uint32_t irq, uint8_t vector, int level_triggered,
			     int active_low)
{
	uint8_t reg = IOAPIC_REG_REDTBL + irq * 2;
	uint32_t low = vector | IOAPIC_MASKED;

	if (active_low)
		low |= IOAPIC_ACTIVE_LOW;
	if (level_triggered)
		low |= IOAPIC_LEVEL_TRIGGERED;
	ioapic_write(reg, ioapic_read(reg) | IOAPIC_MASKED);
	ioapic_write(reg + 1, (uint32_t)boot_apic_id << 24);
	ioapic_write(reg, low);
	routed[irq] = 1;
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

static void lapic_initialize(uint8_t spurious_vector)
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
	flags = mm_irq_save();
	if (ready) {
		int result = -1;

		if (spurious_vector == spurious_irq_vector &&
		    ext_irq_vector_base == legacy_vector_base)
			result = 0;

		mm_irq_restore(flags);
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
	lapic_address = iomap(physical, APIC_MMIO_SIZE);
	if (!lapic_address)
		goto failed;
	ioapic_address = iomap(IOAPIC_DEFAULT_PHYS, APIC_MMIO_SIZE);
	if (!ioapic_address)
		goto unmap;
	version = ioapic_read(IOAPIC_REG_VER);
	ioapic_inputs = ((version >> 16) & 0xffU) + 1;
	if (!version || version == UINT32_MAX ||
	    ioapic_inputs < ISA_IRQ_COUNT || ioapic_inputs > IOAPIC_MAX_INPUTS)
		goto unmap;
	if (!(original_base & IA32_APIC_BASE_ENABLE)) {
		apic_write_msr(IA32_APIC_BASE_MSR,
			       original_base | IA32_APIC_BASE_ENABLE);
		enabled_here = 1;
	}
	version = lapic_read(LAPIC_VERSION);
	max_lvt = (version >> 16) & 0xffU;
	if (!version || version == UINT32_MAX || (version & 0xffU) < 0x10U ||
	    max_lvt < 3)
		goto restore;
	boot_apic_id = lapic_read(LAPIC_ID) >> 24;
	_set_idt_entry(spurious_vector, SEG_KERNEL_CODE,
		       apic_spurious_interrupt, 0);
	/* Quiesce legacy IRQ delivery before masking the firmware ExtINT LINT.
	 * Doing this after LINT0 is masked can leave a stale CPU IRQ request.
	 */
	pic_disable();
	lapic_initialize(spurious_vector);
	for (irq = 0; irq < ioapic_inputs; irq++) {
		uint8_t reg = IOAPIC_REG_REDTBL + irq * 2;

		ioapic_write(reg, ioapic_read(reg) | IOAPIC_MASKED);
		routed[irq] = 0;
	}
	for (irq = 0; irq < ISA_IRQ_COUNT; irq++)
		ioapic_set_route(irq, ext_irq_vector_base + irq, 0, 0);
	spurious_irq_vector = spurious_vector;
	legacy_vector_base = ext_irq_vector_base;
	ready = 1;
	mm_irq_restore(flags);
	return 0;
restore:
	if (enabled_here)
		apic_write_msr(IA32_APIC_BASE_MSR, original_base);
unmap:
	if (ioapic_address)
		iounmap(ioapic_address);
	if (lapic_address)
		iounmap(lapic_address);
	ioapic_address = 0;
	lapic_address = 0;
	ioapic_inputs = 0;
	max_lvt = 0;
failed:
	mm_irq_restore(flags);
	return -1;
}

void lapic_eoi(void)
{
	if (ready)
		lapic_write(LAPIC_EOI, 0);
}

static int lapic_set_mask(uint32_t reg, int masked)
{
	uint32_t flags, value;

	if (!ready || !valid_lvt(reg))
		return -1;
	flags = mm_irq_save();
	value = lapic_read(reg);
	if (!masked && !valid_vector(value & 0xffU)) {
		mm_irq_restore(flags);
		return -1;
	}
	if (masked)
		value |= LAPIC_LVT_MASKED;
	else
		value &= ~LAPIC_LVT_MASKED;
	lapic_write(reg, value);
	mm_irq_restore(flags);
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

int ioapic_configure_irq(uint32_t irq, uint8_t vector, int level_triggered,
			 int active_low)
{
	uint32_t flags;

	if (!ready || irq >= ioapic_inputs || !valid_vector(vector) ||
	    (level_triggered != 0 && level_triggered != 1) ||
	    (active_low != 0 && active_low != 1))
		return -1;
	flags = mm_irq_save();
	ioapic_set_route(irq, vector, level_triggered, active_low);
	mm_irq_restore(flags);
	return 0;
}

static int ioapic_set_mask(uint32_t irq, int masked)
{
	uint32_t flags, value;
	uint8_t reg;

	if (!ready || irq >= ioapic_inputs || (!masked && !routed[irq]))
		return -1;
	flags = mm_irq_save();
	reg = IOAPIC_REG_REDTBL + irq * 2;
	value = ioapic_read(reg);
	if (masked)
		value |= IOAPIC_MASKED;
	else
		value &= ~IOAPIC_MASKED;
	ioapic_write(reg, value);
	mm_irq_restore(flags);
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
