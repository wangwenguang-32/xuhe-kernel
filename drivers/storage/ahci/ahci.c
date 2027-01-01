#include <stdint.h>
#include <pci.h>
#include <ahci.h>
#include <io_mapping.h>
#include <common.h>
#include <dma.h>
#include <irqflags.h>
#include <block_device.h>
#include <mbr.h>

#define AHCI_CAP 0x00
#define AHCI_GHC 0x04
#define AHCI_IS 0x08
#define AHCI_PI 0x0C

#define AHCI_PORT0_BASE 0x100
#define AHCI_PX_CLB (AHCI_PORT0_BASE + 0x00)
#define AHCI_PX_CLBU (AHCI_PORT0_BASE + 0x04)
#define AHCI_PX_FB (AHCI_PORT0_BASE + 0x08)
#define AHCI_PX_FBU (AHCI_PORT0_BASE + 0x0C)
#define AHCI_PX_IS (AHCI_PORT0_BASE + 0x10)
#define AHCI_PX_IE (AHCI_PORT0_BASE + 0x14)
#define AHCI_PX_CMD (AHCI_PORT0_BASE + 0x18)
#define AHCI_PX_TFD (AHCI_PORT0_BASE + 0x20)
#define AHCI_PX_SIG (AHCI_PORT0_BASE + 0x24)
#define AHCI_PX_SSTS (AHCI_PORT0_BASE + 0x28)
#define AHCI_PX_SERR (AHCI_PORT0_BASE + 0x30)
#define AHCI_PX_CI (AHCI_PORT0_BASE + 0x38)

#define SATA_SIG_ATA 0x00000101

#define ATA_CMD_READ_DMA_EXT 0x25
#define ATA_CMD_WRITE_DMA_EXT 0x35
#define ATA_CMD_IDENTIFY 0xEC

#define HBA_PXCMD_ST (1U << 0)
#define HBA_PXCMD_FRE (1U << 4)
#define HBA_PXCMD_FR (1U << 14)
#define HBA_PXCMD_CR (1U << 15)

#define HBA_PXIS_TFES (1U << 30)


typedef struct {
	uint8_t fis_type;
	uint8_t pmport : 4;
	uint8_t rsv0 : 3;
	uint8_t c : 1;
	uint8_t command;
	uint8_t featurel;
	uint8_t lba0;
	uint8_t lba1;
	uint8_t lba2;
	uint8_t device;
	uint8_t lba3;
	uint8_t lba4;
	uint8_t lba5;
	uint8_t featureh;
	uint8_t countl;
	uint8_t counth;
	uint8_t icc;
	uint8_t control;
	uint8_t rsv1[4];
} __attribute__((packed)) ahci_h2d_fis_t;

typedef struct {
	uint32_t dba;
	uint32_t dbau;
	uint32_t rsv0;
	uint32_t dbc_i;
} __attribute__((packed)) ahci_prdt_entry_t;

typedef struct {
	uint8_t cfis[64];
	uint8_t acmd[16];
	uint8_t rsv[48];
	ahci_prdt_entry_t prdt[16];
} __attribute__((packed)) ahci_command_table_t;

typedef struct {
	uint16_t flags;
	uint16_t prdtl;
	uint32_t prdbc;
	uint32_t ctba;
	uint32_t ctbau;
	uint32_t rsv[4];
} __attribute__((packed)) ahci_command_header_t;

ahci_controller_t ahci;

static volatile uint32_t *ahci_mmio;
static void *fis_va;
static int initialized, failed, command_busy;
static uint64_t disk_sectors;

static uint8_t *disk_buf;

static inline void mem_zero(void *buf, uint32_t len)
{
	uint8_t *p = (uint8_t *)buf;
	uint32_t i;
	for (i = 0; i < len; i++)
		p[i] = 0;
}

static ahci_command_header_t *cmdlist_va;
static ahci_command_table_t *cmdtbl_va;

static uint32_t cmdlist_pa;
static uint32_t cmdtbl_pa;
static uint32_t fis_pa;
static uint32_t disk_buf_pa;

static int ahci_wait_port_idle(void)
{
	uint32_t timeout = 1000000;
	while (timeout && timeout--) {
		uint32_t tfd = ahci_mmio[AHCI_PX_TFD / 4];
		if ((tfd & ((1U << 7) | (1U << 3))) == 0)
			return 0;
	}
	return -1;
}

static int ahci_stop_port(void)
{
	uint32_t cmd = ahci_mmio[AHCI_PX_CMD / 4];
	cmd &= ~HBA_PXCMD_ST;
	ahci_mmio[AHCI_PX_CMD / 4] = cmd;

	uint32_t timeout;
	for (timeout = 0; timeout < 1000000; timeout++)
		if (!(ahci_mmio[AHCI_PX_CMD / 4] & HBA_PXCMD_CR))
			break;
	if (timeout == 1000000)
		return -1;

	cmd = ahci_mmio[AHCI_PX_CMD / 4];
	cmd &= ~HBA_PXCMD_FRE;
	ahci_mmio[AHCI_PX_CMD / 4] = cmd;

	timeout = 1000000;
	while (timeout && timeout--) {
		if ((ahci_mmio[AHCI_PX_CMD / 4] & HBA_PXCMD_FR) == 0)
			return 0;
	}
	return -1;
}

static void ahci_start_port(void)
{
	uint32_t cmd = ahci_mmio[AHCI_PX_CMD / 4];
	cmd |= HBA_PXCMD_FRE;
	ahci_mmio[AHCI_PX_CMD / 4] = cmd;
	cmd |= HBA_PXCMD_ST;
	ahci_mmio[AHCI_PX_CMD / 4] = cmd;
}

static void ahci_release_resources(void)
{
	dma_free_coherent(cmdlist_va);
	dma_free_coherent(cmdtbl_va);
	dma_free_coherent(fis_va);
	dma_free_coherent(disk_buf);
	cmdlist_va = 0;
	cmdtbl_va = 0;
	fis_va = 0;
	disk_buf = 0;
	if (ahci_mmio)
		iounmap((uint32_t)ahci_mmio);
	ahci_mmio = 0;
}

static int ahci_block_read(block_device_t *device, uint64_t lba, uint32_t count,
			   void *buffer)
{
	dma_addr_t handle;
	(void)device;
	if (!count || count > 65535 ||
	    dma_map_buffer(buffer, count * 512, 0xffffffffU, &handle))
		return -1;
	int result = ahci_read_sectors(lba, count, handle);
	dma_unmap_buffer(handle, count * 512);
	return result;
}
static int ahci_block_write(block_device_t *device, uint64_t lba,
			    uint32_t count, const void *buffer)
{
	dma_addr_t handle;
	(void)device;
	if (!count || count > 65535 ||
	    dma_map_buffer(buffer, count * 512, 0xffffffffU, &handle))
		return -1;
	int result = ahci_write_sectors(lba, count, handle);
	dma_unmap_buffer(handle, count * 512);
	return result;
}
static const block_operations_t ahci_block_operations = {
	ahci_block_read,
	ahci_block_write,
	0
};
static const struct device_driver ahci_disk_driver = {
	.name = "ahci-disk",
	.description = "AHCI SATA disks",
};
static struct device ahci_disk = {
	.name = "sda",
	.driver = &ahci_disk_driver,
};
static block_device_t ahci_block_device = {
	.owner = &ahci_disk,
	.sector_size = BLK_SECTOR_SIZE,
	.operations = &ahci_block_operations,
};
static int ahci_register_block(void)
{
	if (!ahci_block_device.sectors)
		ahci_block_device.sectors = ahci_get_disk_size();
	return ahci_block_device.sectors ? blk_publish(&ahci_block_device)
					 : -1;
}

static int ahci_initialize_controller(void)
{
	if (initialized)
		return failed ? AHCI_ERR_CMD_FAILED : ahci_register_block();

	if (pci_read32(&ahci.addr, 0x24) & 1U)
		return AHCI_ERR_MMIO_NOT_SET;
	ahci.mmio_pa = (uint32_t)pci_get_bar_addr(&ahci.addr, 5);
	ahci.mmio_size = pci_get_bar_size(&ahci.addr, 5);
	if (!ahci.mmio_pa || ahci.mmio_size < 0x180)
		return AHCI_ERR_MMIO_NOT_SET;
	ahci_mmio = (uint32_t *)iomap(ahci.mmio_pa, ahci.mmio_size);
	if (!ahci_mmio)
		return AHCI_ERR_NO_MEMORY;
	uint16_t command = pci_get_command(&ahci.addr) | PCI_CMD_MEM_SPACE |
			   PCI_CMD_BUS_MASTER | PCI_CMD_INT_DISABLE;
	pci_set_command(&ahci.addr, command);

	ahci_mmio[AHCI_GHC / 4] =
		(ahci_mmio[AHCI_GHC / 4] | (1U << 31)) & ~(1U << 1);

	if ((ahci_mmio[AHCI_PI / 4] & 0x1) == 0) {

		ahci_release_resources();
		return -2;
	}

	uint32_t ssts = ahci_mmio[AHCI_PX_SSTS / 4];
	uint8_t det = ssts & 0x0F;
	uint8_t ipm = (ssts >> 8) & 0x0F;
	if (det != 0x3 || ipm != 0x1) {

		ahci_release_resources();
		return -3;
	}

	if (ahci_mmio[AHCI_PX_SIG / 4] != SATA_SIG_ATA) {

		ahci_release_resources();
		return -4;
	}

	if (ahci_stop_port() != 0) {

		ahci_release_resources();
		return -5;
	}

	cmdlist_va = dma_alloc_coherent(4096, 0xffffffffU, &cmdlist_pa);
	cmdtbl_va = dma_alloc_coherent(4096, 0xffffffffU, &cmdtbl_pa);
	fis_va = dma_alloc_coherent(4096, 0xffffffffU, &fis_pa);
	disk_buf = dma_alloc_coherent(4096, 0xffffffffU, &disk_buf_pa);
	if (!cmdlist_va || !cmdtbl_va || !fis_va || !disk_buf) {
		ahci_release_resources();
		return AHCI_ERR_NO_MEMORY;
	}

	mem_zero(cmdlist_va, 1024);
	mem_zero(cmdtbl_va, sizeof(ahci_command_table_t));
	mem_zero(fis_va, 256);
	mem_zero(disk_buf, 512);

	ahci_mmio[AHCI_PX_CLB / 4] = cmdlist_pa;
	ahci_mmio[AHCI_PX_CLBU / 4] = 0;
	ahci_mmio[AHCI_PX_FB / 4] = fis_pa;
	ahci_mmio[AHCI_PX_FBU / 4] = 0;

	ahci_mmio[AHCI_PX_SERR / 4] = 0xFFFFFFFFU;
	ahci_mmio[AHCI_PX_IS / 4] = 0xFFFFFFFFU;
	ahci_mmio[AHCI_PX_IE / 4] = 0;

	ahci_start_port();
	initialized = 1;
	ahci.port_cnt = 1;
	ahci.cmdlist_va = (uintptr_t)cmdlist_va;
	ahci.cmdlist_pa = cmdlist_pa;
	ahci.cmdtbl_va = (uintptr_t)cmdtbl_va;
	ahci.cmdtbl_pa = cmdtbl_pa;

	return ahci_register_block();
}

/* This backend has one global controller/port. Never overwrite a live one. */
static int controller_claimed;

int ahci_probe(struct pci_device *device)
{
	if (!device || device->class_code != 1 || device->subclass != 6 ||
	    device->programming_interface != 1 || (device->header_type & 0x7f))
		return AHCI_ERR_NOT_FOUND;
	if (controller_claimed)
		return AHCI_ERR_CONTROLLER_BUSY;
	controller_claimed = 1;
	ahci.addr = device->address;
	ahci_disk.parent = &device->dev;
	return ahci_initialize_controller();
}

static const struct pci_device_id ahci_ids[] = {
	{
		.vendor_id = PCI_ANY_ID,
		.device_id = PCI_ANY_ID,
		.class_code = PCI_CLASS_AHCI,
		.class_mask = 0xffffffU,
	},
};

static const struct pci_driver ahci_pci_driver = {
	.driver = {
		.name = "ahci",
		.description = "SATA AHCI controller",
		.bus = &pci_bus_type,
	},
	.ids = ahci_ids,
	.id_count = sizeof(ahci_ids) / sizeof(ahci_ids[0]),
	.probe = ahci_probe,
};

int ahci_register_driver(void)
{
	int error;

	if (!bus_registered(&pci_bus_type))
		return DEVICE_ERR_INVALID;
	/* PCI registration may immediately probe the disk and publish sda. */
	if (!driver_registered(&ahci_disk_driver)) {
		if (!blk_device_region_reserve(&ahci_disk_driver, 0, 0,
					       1U + MBR_PARTITION_COUNT))
			return DEVICE_ERR_NO_SPACE;
		error = driver_register(&ahci_disk_driver);
		if (error) {
			blk_device_region_release(&ahci_disk_driver);
			return error;
		}
	}
	return pci_register_driver(&ahci_pci_driver);
}

#define SECTOR_SIZE 512

#define MAX_PRDT_ENTRIES 16

static int ahci_execute_locked(uint32_t slot, uint32_t cmd_type, uint64_t lba,
			       uint32_t sector_count, uint32_t buf_pa)
{
	if (!initialized || failed || !ahci_mmio || !cmdlist_va || !cmdtbl_va)
		return -1;
	if (slot != 0)
		return AHCI_ERR_INVALID_SECTORS;
	if (ahci_mmio[AHCI_PX_CI / 4])
		return -10;
	if (ahci_wait_port_idle() != 0) {

		return -10;
	}

	mem_zero(&cmdlist_va[slot], sizeof(ahci_command_header_t));
	mem_zero(cmdtbl_va, sizeof(ahci_command_table_t));

	uint32_t prdt_count = (sector_count + 8191) / 8192;
	if (!sector_count || sector_count > 65535 || lba >= (1ULL << 48) ||
	    sector_count > (1ULL << 48) - lba || (buf_pa & 1) ||
	    (uint64_t)buf_pa + (uint64_t)sector_count * 512 > (1ULL << 32) ||
	    prdt_count > MAX_PRDT_ENTRIES) {

		return -14;
	}

	uint32_t remaining = sector_count * SECTOR_SIZE;
	uint32_t i;
	for (i = 0; i < prdt_count; i++) {
		uint32_t size = (remaining > 0x400000) ? 0x400000 : remaining;
		cmdtbl_va->prdt[i].dba = buf_pa + (i * 0x400000);
		cmdtbl_va->prdt[i].dbau = 0;
		cmdtbl_va->prdt[i].dbc_i = (size - 1);
		remaining -= size;
	}

	ahci_h2d_fis_t *cfis = (ahci_h2d_fis_t *)cmdtbl_va->cfis;
	cfis->fis_type = 0x27;
	cfis->c = 1;
	cfis->command = cmd_type;

	cfis->lba0 = (uint8_t)(lba & 0xFF);
	cfis->lba1 = (uint8_t)((lba >> 8) & 0xFF);
	cfis->lba2 = (uint8_t)((lba >> 16) & 0xFF);
	cfis->lba3 = (uint8_t)((lba >> 24) & 0xFF);
	cfis->lba4 = (uint8_t)((lba >> 32) & 0xFF);
	cfis->lba5 = (uint8_t)((lba >> 40) & 0xFF);

	cfis->device = (1U << 6);
	cfis->countl = (uint8_t)(sector_count & 0xFF);
	cfis->counth = (uint8_t)((sector_count >> 8) & 0xFF);

	cmdlist_va[slot].flags = 5U;
	if (cmd_type == ATA_CMD_WRITE_DMA_EXT)
		cmdlist_va[slot].flags |= (1U << 6);
	cmdlist_va[slot].prdtl = prdt_count;
	cmdlist_va[slot].prdbc = 0;
	cmdlist_va[slot].ctba = cmdtbl_pa;
	cmdlist_va[slot].ctbau = 0;

	ahci_mmio[AHCI_PX_IS / 4] = 0xFFFFFFFFU;
	__asm__ volatile("" ::: "memory");
	ahci_mmio[AHCI_PX_CI / 4] = (1U << slot);

	uint32_t timeout;
	for (timeout = 0; timeout < 5000000; timeout++) {
		uint32_t ci = ahci_mmio[AHCI_PX_CI / 4];
		uint32_t is = ahci_mmio[AHCI_PX_IS / 4];
		if ((is & HBA_PXIS_TFES) != 0) {

			return -11;
		}
		if ((ci & (1U << slot)) == 0)
			break;
	}
	if (timeout == 5000000) {

		return -12;
	}

	if (ahci_mmio[AHCI_PX_TFD / 4] & 0x01) {

		return -13;
	}

	return 0;
}

/* Short IRQ-safe try-lock: do not spin if preempting a caller with a command. */
static int ahci_execute_cmd(uint32_t slot, uint32_t command, uint64_t lba,
			    uint32_t count, uint32_t buffer)
{
	uint32_t flags = local_irq_save();
	int result;
	if (command_busy) {
		local_irq_restore(flags);
		return AHCI_ERR_PORT_BUSY;
	}
	command_busy = 1;
	local_irq_restore(flags);
	if (disk_sectors && command != ATA_CMD_IDENTIFY &&
	    (lba >= disk_sectors || count > disk_sectors - lba))
		result = AHCI_ERR_INVALID_SECTORS;
	else
		result = ahci_execute_locked(slot, command, lba, count, buffer);
	if (result == AHCI_ERR_CMD_TIMEOUT || result == AHCI_ERR_CMD_FAILED ||
	    result == AHCI_ERR_CMD_ERROR) {
		/* Stop all controller bus mastering before callers reuse DMA data.
         * No automatic retry/reset: the port must not reuse an in-flight slot. */
		pci_set_command(&ahci.addr, pci_get_command(&ahci.addr) &
						   ~PCI_CMD_BUS_MASTER);
		(void)pci_get_command(&ahci.addr);
		failed = 1;
	}
	__asm__ volatile("" ::: "memory");
	flags = local_irq_save();
	command_busy = 0;
	local_irq_restore(flags);
	return result;
}

int ahci_read_sector(uint64_t lba, uint32_t buf_pa)
{
	return ahci_execute_cmd(0, ATA_CMD_READ_DMA_EXT, lba, 1, buf_pa);
}

int ahci_read_sectors(uint64_t lba, uint32_t sector_count, uint32_t buf_pa)
{
	if (sector_count == 0) {

		return -15;
	}
	return ahci_execute_cmd(0, ATA_CMD_READ_DMA_EXT, lba, sector_count,
				buf_pa);
}

int ahci_write_sector(uint64_t lba, uint32_t buf_pa)
{
	return ahci_execute_cmd(0, ATA_CMD_WRITE_DMA_EXT, lba, 1, buf_pa);
}

int ahci_write_sectors(uint64_t lba, uint32_t sector_count, uint32_t buf_pa)
{
	if (sector_count == 0) {

		return -15;
	}
	return ahci_execute_cmd(0, ATA_CMD_WRITE_DMA_EXT, lba, sector_count,
				buf_pa);
}

int ahci_identify_disk(uint32_t buf_pa)
{
	return ahci_execute_cmd(0, ATA_CMD_IDENTIFY, 0, 1, buf_pa);
}

uint64_t ahci_get_disk_size(void)
{
	if (disk_sectors)
		return disk_sectors;
	uint16_t *id = (uint16_t *)disk_buf;
	uint64_t sectors;
	if (!disk_buf || ahci_identify_disk(disk_buf_pa))
		return 0;
	/* This transport uses READ/WRITE DMA EXT and 512-byte logical sectors. */
	if (!(id[83] & (1U << 10)))
		return 0;
	if ((id[106] & 0xD000) == 0x5000 &&
	    ((uint32_t)id[117] | ((uint32_t)id[118] << 16)) != 256)
		return 0;
	sectors = (uint64_t)id[100] | ((uint64_t)id[101] << 16) |
		  ((uint64_t)id[102] << 32) | ((uint64_t)id[103] << 48);
	if (!sectors || sectors > (1ULL << 48))
		return 0;
	disk_sectors = sectors;
	ahci.ports[0].type = PORT_HDD;
	ahci.ports[0].total_sectors = sectors;
	ahci.ports[0].sector_size = 512;
	ahci.ports[0].capacity = sectors * 512;
	return sectors;
}

int ahci_is_disk_ready(void)
{
	if (!initialized || failed || !ahci_mmio)
		return 0;
	uint32_t ssts = ahci_mmio[AHCI_PX_SSTS / 4];
	uint8_t det = ssts & 0x0F;
	uint8_t ipm = (ssts >> 8) & 0x0F;

	if (det == 0x3 && ipm == 0x1) {
		return AHCI_ERR_NOT_FOUND;
	}
	return 0;
}

uint32_t ahci_get_disk_status(void)
{
	return ahci_mmio ? ahci_mmio[AHCI_PX_TFD / 4] : 0;
}

typedef char
	ahci_header_size_check[(sizeof(ahci_command_header_t) == 32) ? 1 : -1];
typedef char ahci_fis_size_check[(sizeof(ahci_h2d_fis_t) == 20) ? 1 : -1];
