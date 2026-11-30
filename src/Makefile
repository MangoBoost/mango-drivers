# SPDX-License-Identifier: GPL-2.0

TOPLEVEL := $(shell pwd)
KVERSION := $(shell uname -r)
KERNEL_BUILD ?= /lib/modules/$(KVERSION)/build
MANGO_FLAGS :=

# Version string surfaced by modinfo and sysfs.
MANGO_VERSION ?= 1.0.0
MANGO_FLAGS += -DMANGO_DRV_VERSION='"$(MANGO_VERSION)"'

# Kernel API probes, the mango_compat/ headers and the kernel-header stubs
include $(TOPLEVEL)/libcompat/compat.mk

export TOPLEVEL
export KERNEL_BUILD
export MANGO_FLAGS
export MANGO_VERSION
export KCFLAGS

# Every driver directory present in the tree, then the auxiliary drivers
# under mango_aux/, named by their path (mango_aux/net builds
# mango-aux-net.ko).
MODULES := $(notdir $(patsubst %/,%,$(dir $(wildcard $(TOPLEVEL)/mango_*/Makefile))))
AUX_MODULES := $(if $(wildcard $(TOPLEVEL)/mango_aux/net/Makefile),mango_aux/net)
MODULES += $(AUX_MODULES)

.PHONY: all clean modules_install $(MODULES)

all: $(MODULES)

# mango_core reads mango_mgmt's Module.symvers, the auxiliary drivers both.
mango_core: mango_mgmt
$(AUX_MODULES): mango_mgmt mango_core

$(MODULES):
	$(MAKE) -C $(TOPLEVEL)/$@
	cp $(TOPLEVEL)/$@/$(subst /,-,$(subst _,-,$@)).ko $(TOPLEVEL)

# kbuild's clean walks a module's own tree; libqdma builds through the
# mango_core/libqdma symlink and its objects sit outside it.
clean:
	set -e; $(foreach m,$(MODULES),$(MAKE) -C $(TOPLEVEL)/$(m) clean;)
	rm -f $(TOPLEVEL)/*.ko
	find $(TOPLEVEL)/libqdma -type f \( -name '*.o' -o -name '.*.cmd' \
		-o -name '*.mod' -o -name '*.mod.c' -o -name 'Module.symvers' \
		-o -name 'modules.order' \) -delete

modules_install:
	set -e; $(foreach m,$(MODULES),$(MAKE) -C $(TOPLEVEL)/$(m) install;)
