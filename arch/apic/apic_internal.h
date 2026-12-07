#ifndef XUHE_APIC_INTERNAL_H
#define XUHE_APIC_INTERNAL_H

#include <apic.h>

#define APIC_MMIO_SIZE 4096U
#define APIC_MIN_VECTOR 0x20U
#define APIC_SYSCALL_VECTOR 0x80U
#define IOAPIC_MAX_INPUTS ((256U - IOAPIC_REG_REDTBL) / 2)
#define IOAPIC_MASKED (1U << 16)
#define ISA_IRQ_COUNT 16U

/* Private UP controller state, published as ready only after full init. */
struct apic_state {
	uint32_t lapic_address;
	uint32_t ioapic_address;
	uint32_t ioapic_inputs;
	uint32_t max_lvt;
	uint8_t boot_apic_id;
	uint8_t spurious_irq_vector;
	uint8_t legacy_vector_base;
	uint8_t routed[IOAPIC_MAX_INPUTS];
	int ready;
};
extern struct apic_state apic_state;

/* Private interfaces used by the initialization coordinator. */
uint64_t apic_read_msr(uint32_t msr);
void apic_write_msr(uint32_t msr, uint64_t value);
int apic_vector_valid(uint8_t vector);
void lapic_initialize(uint8_t spurious_vector);
void ioapic_set_route(uint32_t irq, uint8_t vector, int level_triggered,
		      int active_low);

#endif
