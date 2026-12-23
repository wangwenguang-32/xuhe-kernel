ENTRY(multiboot_entry)
SECTIONS {
    . = 0x100000;
    _boot_start = .;
    .boot.text  : { *(.boot.text) }
    .boot.bss   : { *(.boot.bss) }
    .boot.data  : { *(.boot.data) }
    _boot_end = .;

    . = ALIGN(4096);
    . += 0xC0000000;
    _kernel_start = .;

    .text BLOCK(4K) : AT(ADDR(.text) - 0xC0000000) {
        *(.text)
    }
    .rodata : { *(.rodata .rodata.*) }
    .data : { *(.data) }
    .bss : { _bss_start = .; *(.bss .bss.*) *(COMMON) _bss_end = .; }
    . = ALIGN(4096);
    _kernel_end = . ;
}