CROSS_COMPILE =
AS		= $(CROSS_COMPILE)as
LD		= $(CROSS_COMPILE)ld
CC		= $(CROSS_COMPILE)gcc
CPP		= $(CC) -E
AR		= $(CROSS_COMPILE)ar
NM		= $(CROSS_COMPILE)nm

STRIP		= $(CROSS_COMPILE)strip
OBJCOPY		= $(CROSS_COMPILE)objcopy
OBJDUMP		= $(CROSS_COMPILE)objdump

export AS LD CC CPP AR NM
export STRIP OBJCOPY OBJDUMP

TOPDIR := $(CURDIR)
CFLAGS := -m32 -fno-builtin -fno-stack-protector -nostartfiles -g -std=gnu99
CFLAGS += -I $(TOPDIR)/include
LDFLAGS := -T linker.lds -m32 -nostdlib -Wl,--build-id=none

export TOPDIR CFLAGS LDFLAGS

TARGET := kernel.bin
obj-y += arch/ init/ kernel/ mm/ drivers/ fs/

.PHONY: all clean distclean
all: $(TARGET)
	$(call status,READY,$(TARGET))

include Makefile.build

$(TARGET): built-in.o linker.lds
	$(call status,LD,$@)
	$(Q)$(CC) -o $@ $< $(LDFLAGS)

clean:
	$(call status,CLEAN,*.o $(TARGET))
	$(Q)rm -f $(shell find -name "*.o") $(TARGET)

distclean: clean
	$(call status,CLEAN,*.d)
	$(Q)rm -f $(shell find -name "*.d")
