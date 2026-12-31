#ifndef PCI_H
#define PCI_H

#include <stdint.h>
#include <common.h>
#include <device.h>

#define PCI_ADDR 0xCF8
#define PCI_DATA 0xCFC
#define PCI_MAX_BUS 256U

// PCI Command 寄存器 位定义
#define PCI_CMD_IO_SPACE (1 << 0)      // 0: IO 空间使能
#define PCI_CMD_MEM_SPACE (1 << 1)     // 1: MMIO 内存空间使能
#define PCI_CMD_BUS_MASTER (1 << 2)    // 2: 总线主控（DMA 使能）
#define PCI_CMD_SPECIAL_CYCLE (1 << 3) // 3: 特殊周期（几乎不用）
#define PCI_CMD_MEM_WI_INV (1 << 4)    // 4: 内存写并刷新
#define PCI_CMD_VGA_PALETTE (1 << 5)   // 5: VGA 调色板侦测
#define PCI_CMD_PARITY_ERR (1 << 6)    // 6: 奇偶校验错误响应
#define PCI_CMD_SERR_ENABLE (1 << 8)   // 8: SERR 系统错误使能
#define PCI_CMD_INT_DISABLE (1 << 10)  // 10: 中断禁用（1=禁用）

typedef union pci_config_space {
	uint32_t words[16];
	struct {
		uint16_t vendorId;
		uint16_t deviceId;
		uint16_t command;
		uint16_t status;
		uint8_t revisionId;
		uint8_t programmingInterface;
		uint8_t subclass;
		uint8_t classCode;
		uint8_t cacheLineSize;
		uint8_t latTimer;
		uint8_t headerType;
		uint8_t BIST;
		uint32_t BAR[6];
		uint32_t cardbusCIS;
		uint16_t subsysVendorId;
		uint16_t subsysId;
		uint32_t expansionRomAddr;
		uint32_t reserved0;
		uint32_t reserved1;
		uint8_t intrLine;
		uint8_t intrPin;
		uint8_t minGrant;
		uint8_t maxLatency;
	};
} __attribute__((__packed__)) pci_config_space;

typedef struct pci_address {
	uint8_t bus, device, function;
} pci_address;

typedef struct pci_scan_state {
	uint16_t vendorId;
	uint16_t deviceId;
	pci_address nextAddr;
	pci_address addr;
} pci_scan_state;

#define PCI_ANY_ID 0xffffU
#define PCI_CLASS_AHCI 0x010601U

extern const struct bus_type pci_bus_type;

struct pci_device {
	struct device dev;
	pci_address address;
	uint16_t vendor_id;
	uint16_t device_id;
	uint8_t revision;
	uint8_t programming_interface;
	uint8_t subclass;
	uint8_t class_code;
	uint8_t header_type;
};

struct pci_device_id {
	uint16_t vendor_id;
	uint16_t device_id;
	uint32_t class_code;
	uint32_t class_mask;
};

struct pci_driver {
	struct device_driver driver;
	const struct pci_device_id *ids;
	uint32_t id_count;
	int (*probe)(struct pci_device *device);
};

/* Initialize the bus before registering drivers or scanning hardware.
 * Drivers may register on either side of the scan. Set driver.bus to
 * &pci_bus_type and inspect pci_device.dev for the binding result. */
int pci_bus_init(void);
int pci_register_driver(const struct pci_driver *driver);
/* Enumerate once during boot. A completed scan can be called again safely. */
int pci_scan_devices(void);
uint32_t pci_get_device_count(void);
const struct pci_device *pci_get_device(uint32_t index);

uint32_t pci_read32(pci_address *addr, uint8_t offset);
uint32_t pci_read16(pci_address *addr, uint8_t offset);
uint32_t pci_read8(pci_address *addr, uint8_t offset);
void pci_write32(pci_address *addr, uint8_t offset, uint32_t value);
void pci_write16(pci_address *addr, uint8_t offset, uint32_t value);
void pci_write8(pci_address *addr, uint8_t offset, uint32_t value);
/* Raw configuration-space iterator for callers such as SVGA.
 * Does not publish devices or change the PCI registry. */
bool pci_scan_device(pci_scan_state *state);
bool pci_find_device(uint16_t vendorId, uint16_t deviceId, pci_address *addrOut);
uint32_t pci_get_bar_addr(pci_address *addr, uint32_t index);
uint32_t pci_get_bar_size(pci_address *addr, uint32_t index);
void pci_set_command(pci_address *addr, uint16_t command);
uint16_t pci_get_command(pci_address *addr);

#endif
