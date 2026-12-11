# cedar-ve-h5 top-level build
#
#   make                     build both modules against the running kernel
#   make KDIR=/path/to/linux  build against a specific kernel tree
#   make ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- KDIR=...   cross build
#   make clean
#
KDIR ?= /lib/modules/$(shell uname -r)/build
PWD  := $(CURDIR)

MODULES := kernel/cedar_ve kernel/ion_shim

all:
	@for m in $(MODULES); do \
		$(MAKE) -C $(KDIR) M=$(PWD)/$$m $(if $(ARCH),ARCH=$(ARCH)) \
			$(if $(CROSS_COMPILE),CROSS_COMPILE=$(CROSS_COMPILE)) modules || exit 1; \
	done
	@echo
	@echo "built:"
	@ls -l kernel/cedar_ve/cedar_ve.ko kernel/ion_shim/ion_shim.ko

clean:
	@for m in $(MODULES); do \
		$(MAKE) -C $(KDIR) M=$(PWD)/$$m clean || true; \
	done

.PHONY: all clean
