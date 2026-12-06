# PCI discovery and driver binding

Boot order:

    main -> drivers_init -> tty_init -> tty_register_device
                        -> ahci_register_driver -> pci_register_driver
                        -> pci_init -> discover_function -> bind_device
                                                          -> ahci_probe
                                                          -> register sda
         -> rootfs_init -> MBR scan -> root= selection -> Ext2 mount

PCI enumeration now initiates AHCI probing. rootfs_init has no AHCI dependency;
it uses the block registry regardless of the underlying driver.

pci_register_driver takes a static pci_driver with an ID table and probe
callback. Register drivers before pci_init. IDs can match vendor/device or a
masked 24-bit class:subclass:programming-interface code. AHCI matches 01:06:01,
not a fixed Intel device ID. Each discovered record holds its PCI address,
identity/class bytes, bound driver and last probe error. A failed probe is
logged and enumeration continues. Successful binding prevents another driver
from claiming that record. Repeated pci_init does not reprobe devices.

pci.c provides configuration mechanism #1 access and legacy scan helpers.
Byte/word accesses select the appropriate data-port lane; address/data pairs
are protected against UP interrupts. Legacy scan skips absent functions and
includes the final BDF without wrapping. PCI_FindDevice remains available for
existing callers such as SVGA; AHCI no longer calls it.

driver.c enumerates segment 0 buses 0-255, slots 0-31 and functions 0-7 for
multifunction devices. Existing firmware bus/resource assignments are used;
there is no bridge resource assignment, ECAM, hotplug, removal or SMP locking.
Storage is bounded to 256 devices and 16 drivers. BAR helpers support IO and
32-bit memory BARs; unsupported memory BAR types return zero. BAR sizing
briefly disables address decoding and restores both BAR and command register.

The AHCI backend still owns one global controller and port 0. It claims only
its first matching controller (including a failed attempt); later probes return
AHCI_ERR_CONTROLLER_BUSY and cannot overwrite live state. This is not
multi-controller or multi-port support. It uses polling with legacy INTx
disabled. IRQ routing and ATA cache flush remain separate future work.

Run without compiling or touching hardware:

    python drivers/bus/pci/test_pci.py
    python init/test_rootfs.py

The tests interpret actual C control flow with mocked PCI/configuration IO.
They cover holes, multifunction devices, another bus, class/vendor/device
matching, failed binding, repeated scan, AHCI address handoff/single-controller
protection, legacy scan terminal BDF and byte/word data-port lanes. They do not
verify physical hardware timing, DMA, or successful kernel boot. No build or
QEMU execution was performed for this refactor.
