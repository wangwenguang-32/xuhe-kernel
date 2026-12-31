#ifndef XUHE_DRIVERS_H
#define XUHE_DRIVERS_H

/* Initialize buses, built-in drivers and character devices, then scan PCI. */
int drivers_init(void);
/* Publish interrupt-dependent devices after APIC setup. */
int platform_devices_init(void);

#endif
