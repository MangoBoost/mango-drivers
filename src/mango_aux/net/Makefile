# SPDX-License-Identifier: GPL-2.0

# The top-level makefile defines required variables and flags.
ifeq ($(MAKELEVEL),0)
  $(error Please use the top-level Makefile to build this driver)
endif

MOD_NAME := mango-aux-net
obj-m += $(MOD_NAME).o

# -O3 is what the data path has always been built with.
ccflags-y := -O3 -Werror -I$(src) -I$(src)/libvirtio -I$(TOPLEVEL)/mango_core \
             -I$(TOPLEVEL)/mango_mgmt -I$(TOPLEVEL)/mango_mgmt/smi $(MANGO_FLAGS)

# The build id in this module's version string.
BUILD_ID_OBJS := mod.o
include $(TOPLEVEL)/mango_mgmt/smi/build_id.mk

# Every source in the tree (backend/, backend/bnic_regmap/, libvirtio/), less
# the .mod.c modpost generates. kbuild sets $(src); on the top-level
# Makefile's own pass it is empty and the globs would walk the filesystem
# from /, so they are rooted at . there, where their value is unused.
MANGO_SRC := $(if $(src),$(src),.)
BASE_OBJS := $(patsubst $(MANGO_SRC)/%.c,%.o,\
  $(filter-out %.mod.c,\
    $(wildcard $(MANGO_SRC)/*.c $(MANGO_SRC)/*/*.c $(MANGO_SRC)/*/*/*.c)))
$(MOD_NAME)-objs = $(BASE_OBJS)

# Symbols of the modules this one calls, and of modules built outside this
# tree (e.g. by a Yocto recipe).
EXTRA_SYMBOLS := $(KBUILD_EXTRA_SYMBOLS) \
                 $(TOPLEVEL)/mango_mgmt/Module.symvers \
                 $(TOPLEVEL)/mango_core/Module.symvers

all:
	$(MAKE) -C $(KERNEL_BUILD) M=$(CURDIR) modules KBUILD_EXTRA_SYMBOLS="$(EXTRA_SYMBOLS)"

install:
	$(MAKE) -C $(KERNEL_BUILD) M=$(CURDIR) modules_install KBUILD_EXTRA_SYMBOLS="$(EXTRA_SYMBOLS)"

clean:
	$(MAKE) -C $(KERNEL_BUILD) M=$(CURDIR) clean
