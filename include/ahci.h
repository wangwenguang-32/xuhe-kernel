#ifndef AHCI_H
#define AHCI_H

#include <stdint.h>
#include <pci.h>

typedef enum {
	PORT_NONE = 0,
	PORT_HDD = 1,
	PORT_SSD = 2,
} PortType;

typedef struct AhciPort {
	PortType type;
	char serial[21];
	char model[41];
	char firmware[9];
	uint64_t total_sectors;
	uint32_t sector_size;
	uint64_t capacity;
} AhciPort;

typedef struct AhciController {
	pci_address addr;

	uint32_t mmio_pa;
	uint32_t mmio_size;

	uint8_t port_cnt;
	AhciPort ports[32];

	uintptr_t cmdlist_va;
	uint32_t cmdlist_pa;
	uintptr_t cmdtbl_va;
	uint32_t cmdtbl_pa;
} AhciController;
typedef AhciController ahci_controller_t;

extern ahci_controller_t ahci;

/* Register the disk driver before the PCI controller can probe. */
int ahci_register_driver(void);
/* The PCI bus calls probe after matching the AHCI class and interface. */
int ahci_probe(struct pci_device *device);

int ahci_read_sector(uint64_t lba, uint32_t buf_pa);
int ahci_read_sectors(uint64_t lba, uint32_t sector_count, uint32_t buf_pa);
int ahci_write_sector(uint64_t lba, uint32_t buf_pa);
int ahci_write_sectors(uint64_t lba, uint32_t sector_count, uint32_t buf_pa);
int ahci_identify_disk(uint32_t buf_pa);
uint64_t ahci_get_disk_size(void);
int ahci_is_disk_ready(void);
uint32_t ahci_get_disk_status(void);

#define AHCI_ERR_CONTROLLER_BUSY -18
#define AHCI_ERR_NOT_FOUND -16
#define AHCI_ERR_NO_MEMORY -17

#define AHCI_ERR_MMIO_NOT_SET -1
#define AHCI_ERR_PORT_NOT_IMPL -2
#define AHCI_ERR_LINK_NOT_READY -3
#define AHCI_ERR_NOT_SATA_DISK -4
#define AHCI_ERR_STOP_PORT_FAIL -5
#define AHCI_ERR_PORT_BUSY -10
#define AHCI_ERR_CMD_FAILED -11
#define AHCI_ERR_CMD_TIMEOUT -12
#define AHCI_ERR_CMD_ERROR -13
#define AHCI_ERR_INVALID_SECTORS -15

#endif
