#include <io.h>
#include <pci.h>
#include <irqflags.h>

static uint32_t config_address(const PCIAddress *addr, uint8_t offset)
{
	return (1U << 31) | ((uint32_t)addr->bus << 16) |
	       ((uint32_t)addr->device << 11) |
	       ((uint32_t)addr->function << 8) | (offset & 0xfc);
}

uint32_t PCI_Read32(PCIAddress *addr, uint8_t offset)
{
	uint32_t flags = local_irq_save(), value;

	outl(PCI_ADDR, config_address(addr, offset));
	value = inl(PCI_DATA);
	local_irq_restore(flags);
	return value;
}

uint32_t PCI_Read16(PCIAddress *addr, uint8_t offset)
{
	uint32_t flags = local_irq_save(), value;

	outl(PCI_ADDR, config_address(addr, offset));
	value = inw(PCI_DATA + (offset & 2));
	local_irq_restore(flags);
	return value;
}

uint32_t PCI_Read8(PCIAddress *addr, uint8_t offset)
{
	uint32_t flags = local_irq_save(), value;

	outl(PCI_ADDR, config_address(addr, offset));
	value = inb(PCI_DATA + (offset & 3));
	local_irq_restore(flags);
	return value;
}

void PCI_Write32(PCIAddress *addr, uint8_t offset, uint32_t value)
{
	uint32_t flags = local_irq_save();

	outl(PCI_ADDR, config_address(addr, offset));
	outl(PCI_DATA, value);
	local_irq_restore(flags);
}

void PCI_Write16(PCIAddress *addr, uint8_t offset, uint32_t value)
{
	uint32_t flags = local_irq_save();

	outl(PCI_ADDR, config_address(addr, offset));
	outw(PCI_DATA + (offset & 2), value);
	local_irq_restore(flags);
}

void PCI_Write8(PCIAddress *addr, uint8_t offset, uint32_t value)
{
	uint32_t flags = local_irq_save();

	outl(PCI_ADDR, config_address(addr, offset));
	outb(PCI_DATA + (offset & 3), value);
	local_irq_restore(flags);
}

bool PCI_ScanDevice(PCIScanState *state)
{
	PCIAddress current;
	uint32_t identity;

	if (!state)
		return false;
	while (state->nextAddr.device < 32) {
		current = state->nextAddr;
		if (++state->nextAddr.function == 8) {
			state->nextAddr.function = 0;
			if (++state->nextAddr.device == 32 &&
			    (uint32_t)state->nextAddr.bus + 1 < PCI_MAX_BUS) {
				state->nextAddr.device = 0;
				state->nextAddr.bus++;
			}
		}
		identity = PCI_Read32(&current, 0);
		if ((identity & 0xffffU) == 0xffffU)
			continue;
		state->addr = current;
		state->vendorId = identity & 0xffffU;
		state->deviceId = identity >> 16;
		return true;
	}
	return false;
}

bool PCI_FindDevice(uint16_t vendor, uint16_t device, PCIAddress *address)
{
	PCIScanState state = {0};

	if (!address)
		return false;
	while (PCI_ScanDevice(&state)) {
		if (state.vendorId == vendor && state.deviceId == device) {
			*address = state.addr;
			return true;
		}
	}
	return false;
}

/* These legacy BAR helpers expose only IO or 32-bit memory BARs. */
uint32_t PCI_GetBarAddr(PCIAddress *addr, uint32_t index)
{
	uint32_t bar;

	if (index >= 6)
		return 0;
	bar = PCI_Read32(addr, 0x10 + index * 4);
	if (bar & 1)
		return bar & ~3U;
	if (bar & 6)
		return 0;
	return bar & ~15U;
}

uint32_t PCI_GetBarSize(PCIAddress *addr, uint32_t index)
{
	uint32_t flags, old, mask;
	uint16_t command;
	uint8_t offset;

	if (index >= 6)
		return 0;
	offset = 0x10 + index * 4;
	flags = local_irq_save();
	old = PCI_Read32(addr, offset);
	if (!(old & 1) && (old & 6)) {
		local_irq_restore(flags);
		return 0;
	}
	command = PCI_GetCommand(addr);
	PCI_SetCommand(addr, command & ~(PCI_CMD_IO_SPACE | PCI_CMD_MEM_SPACE));
	PCI_Write32(addr, offset, 0xffffffffU);
	mask = PCI_Read32(addr, offset);
	PCI_Write32(addr, offset, old);
	PCI_SetCommand(addr, command);
	local_irq_restore(flags);
	mask &= old & 1 ? ~3U : ~15U;
	return mask ? ~mask + 1 : 0;
}

void PCI_SetCommand(PCIAddress *addr, uint16_t command)
{
	PCI_Write16(addr, 4, command);
}

uint16_t PCI_GetCommand(PCIAddress *addr)
{
	return PCI_Read16(addr, 4);
}
