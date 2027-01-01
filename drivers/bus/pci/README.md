# PCI discovery and driver binding

The [bus adapter](bus.c) registers the PCI bus and supplies matching and probe
callbacks to the [device core](../../core/bus.c). The [driver entry point](driver.c)
validates each driver. The [scanner](scan.c) reads configuration space and
publishes PCI functions to the core. A PCI function embeds a
`struct device` and a PCI driver embeds a `struct device_driver`.

```text
drivers_init
  device_registries_init -> char_registry_init, blk_registry_init
  buses_init -> pci_bus_init -> bus_register
  builtin_drivers_init -> ahci_register_driver
    blk_device_region_reserve(&ahci_disk_driver, 0, 0, 1 + MBR_PARTITION_COUNT)
    driver_register(&ahci_disk_driver)
    pci_register_driver(&ahci_pci_driver) -> driver_register
  character_devices_init
  pci_scan_devices -> discover_function -> bus_register_device
    bus_probe_device -> pci_match -> pci_probe -> ahci_probe
      blk_publish(sda)
rootfs_init -> partition_scan_mbr -> blk_publish(sda1)
```

Call `pci_bus_init()` before registering a PCI driver or scanning devices.
Both operations return `DEVICE_ERR_INVALID` if the bus is missing. An early
scan leaves the configuration space untouched and can be retried after init.

Set `driver.bus = &pci_bus_type` on a permanent `struct pci_driver` and
provide an ID table and a typed probe. Register it with `pci_register_driver()`
before or after enumeration. A table entry can match vendor, device and a
masked 24-bit class code. AHCI matches class 01:06:01. Multiple matching
entries in one table produce a single probe for the function.

Register a child device's driver before registering its controller driver.
PCI registration can probe an already enumerated controller immediately.
AHCI reserves five block numbers for `ahci-disk` before driver registration.
The disk uses the first minor and up to four MBR partitions share the region.

A discovered function has a stable name such as `0000:00:1f.2`.
`pci_device.device_id` is the PCI product ID. The controller has no device node.
A disk created by the controller receives its `block_device_t.device_id`
from the block layer. Its `owner` points to the disk model object, whose
`parent` points to the controller.

Look at `dev.driver`, `dev.state` and `dev.probe_error` for the binding
result. A failed probe leaves the device available to other drivers.
A successful binding is permanent. Once `pci_scan_devices()` completes,
further calls return success without reading configuration space. Registering
the same driver again leaves existing bindings alone.

## Limits

The configuration backend uses mechanism 1 on segment zero. Enumeration
covers buses 0–255, slots 0–31 and functions 0–7 on multifunction devices.
It relies on firmware resource assignments and stores up to 256 functions.
Driver slots are shared with other buses under `MAX_BUS_DRIVERS`.
Registration runs serially during boot. There is no hotplug or removal.

[scan.c](scan.c) also provides the raw `pci_scan_device()` iterator used by
`pci_find_device()` for SVGA. Neither helper publishes devices.
[pci.c](pci.c) protects address/data port pairs from local interrupts.
BAR helpers support I/O and 32-bit memory BARs. Sizing temporarily disables
address decoding and restores both the BAR and command register.

The AHCI backend owns one controller and port 0. It reserves the first
matching controller even if initialization fails. Later attempts return
`AHCI_ERR_CONTROLLER_BUSY`. The backend uses polling with INTx disabled.

## Host verification

Run from the repository root with Clang, Python and pycparser installed.

```sh
python -B drivers/bus/pci/test_pci.py
python -B init/test_rootfs.py
```

The [native test](tests/test_pci.c) exercises `drivers_init()`, delayed keyboard
publication, a conflicting bus name and both registration orders. It links the
real adapters, scanner, device core, memory devices and block layer to simulated
configuration reads and test drivers. The Python tests interpret the legacy I/O
helpers and AHCI address handoff. Hardware timing, DMA and kernel boot require
separate validation.
