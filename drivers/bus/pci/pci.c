#include <io.h>
#include <pci.h>
#include <irqflags.h>

static uint32_t config_address(const pci_address *addr, uint8_t offset)
{
	return (1U << 31) | ((uint32_t)addr->bus << 16) |
	       ((uint32_t)addr->device << 11) |
	       ((uint32_t)addr->function << 8) | (offset & 0xfc);
}

uint32_t pci_read32(pci_address *addr, uint8_t offset)
{
	uint32_t flags = local_irq_save(), value;

	outl(PCI_ADDR, config_address(addr, offset));
	value = inl(PCI_DATA);
	local_irq_restore(flags);
	return value;
}

uint32_t pci_read16(pci_address *addr, uint8_t offset)
{
	uint32_t flags = local_irq_save(), value;

	outl(PCI_ADDR, config_address(addr, offset));
	value = inw(PCI_DATA + (offset & 2));
	local_irq_restore(flags);
	return value;
}

uint32_t pci_read8(pci_address *addr, uint8_t offset)
{
	uint32_t flags = local_irq_save(), value;

	outl(PCI_ADDR, config_address(addr, offset));
	value = inb(PCI_DATA + (offset & 3));
	local_irq_restore(flags);
	return value;
}

void pci_write32(pci_address *addr, uint8_t offset, uint32_t value)
{
	uint32_t flags = local_irq_save();

	outl(PCI_ADDR, config_address(addr, offset));
	outl(PCI_DATA, value);
	local_irq_restore(flags);
}

void pci_write16(pci_address *addr, uint8_t offset, uint32_t value)
{
	uint32_t flags = local_irq_save();

	outl(PCI_ADDR, config_address(addr, offset));
	outw(PCI_DATA + (offset & 2), value);
	local_irq_restore(flags);
}

void pci_write8(pci_address *addr, uint8_t offset, uint32_t value)
{
	uint32_t flags = local_irq_save();

	outl(PCI_ADDR, config_address(addr, offset));
	outb(PCI_DATA + (offset & 3), value);
	local_irq_restore(flags);
}

/* These legacy BAR helpers expose only IO or 32-bit memory BARs. */
uint32_t pci_get_bar_addr(pci_address *addr, uint32_t index)
{
	uint32_t bar;

	if (index >= 6)
		return 0;
	bar = pci_read32(addr, 0x10 + index * 4);
	if (bar & 1)
		return bar & ~3U;
	if (bar & 6)
		return 0;
	return bar & ~15U;
}

uint32_t pci_get_bar_size(pci_address *addr, uint32_t index)
{
	uint32_t flags, old, mask;
	uint16_t command;
	uint8_t offset;

	if (index >= 6)
		return 0;
	offset = 0x10 + index * 4;
	flags = local_irq_save();
	old = pci_read32(addr, offset);
	if (!(old & 1) && (old & 6)) {
		local_irq_restore(flags);
		return 0;
	}
	command = pci_get_command(addr);
	pci_set_command(addr, command & ~(PCI_CMD_IO_SPACE | PCI_CMD_MEM_SPACE));
	pci_write32(addr, offset, 0xffffffffU);
	mask = pci_read32(addr, offset);
	pci_write32(addr, offset, old);
	pci_set_command(addr, command);
	local_irq_restore(flags);
	mask &= old & 1 ? ~3U : ~15U;
	return mask ? ~mask + 1 : 0;
}

void pci_set_command(pci_address *addr, uint16_t command)
{
	pci_write16(addr, 4, command);
}

uint16_t pci_get_command(pci_address *addr)
{
	return pci_read16(addr, 4);
}
