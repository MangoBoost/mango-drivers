# SPDX-License-Identifier: GPL-2.0

# The top-level makefile defines required variables and flags.
ifeq ($(MAKELEVEL),0)
  $(error Please use the top-level Makefile to build this driver)
endif

MOD_NAME := mango-core
obj-m += $(MOD_NAME).o

ccflags-y := -Werror -I$(TOPLEVEL)/uapi -I$(src) -I$(TOPLEVEL)/mango_mgmt \
             -I$(src)/libqdma -I$(src)/libqdma/qdma_access $(MANGO_FLAGS)

# The build id in this module's version string.
BUILD_ID_OBJS := mod.o
include $(TOPLEVEL)/mango_mgmt/smi/build_id.mk

# Every source in the tree, libqdma through the symlink included, less the
# .mod.c modpost generates.
BASE_OBJS := $(patsubst $(src)/%.c,%.o,\
  $(filter-out %.mod.c,\
    $(wildcard $(src)/*.c $(src)/*/*.c $(src)/libqdma/*/*.c \
              $(src)/libqdma/*/*/*.c)))
$(MOD_NAME)-objs = $(BASE_OBJS)

# The management driver's exports.
EXTRA_SYMBOLS := $(KBUILD_EXTRA_SYMBOLS) $(TOPLEVEL)/mango_mgmt/Module.symvers

all:
	$(MAKE) -C $(KERNEL_BUILD) M=$(CURDIR) modules KBUILD_EXTRA_SYMBOLS="$(EXTRA_SYMBOLS)"

install:
	$(MAKE) -C $(KERNEL_BUILD) M=$(CURDIR) modules_install KBUILD_EXTRA_SYMBOLS="$(EXTRA_SYMBOLS)"

clean:
	$(MAKE) -C $(KERNEL_BUILD) M=$(CURDIR) clean
