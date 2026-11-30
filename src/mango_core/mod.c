// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2023, MangoBoost, Inc. All rights reserved.
 */

#include <linux/module.h>
#include <mango_compat/device_link.h>

#include "smi_build_id.h"
#include "dma.h"
#include "cdev.h"
#include "dev.h"
#include "debugfs.h"

#include "transport/pcie.h"

bool verbose = false;

module_param(verbose, bool, 0644);
MODULE_PARM_DESC(verbose, "Enable verbose mode");
EXPORT_SYMBOL(verbose);

char *mango_core_mgmt = "";
module_param_named(mgmt, mango_core_mgmt, charp, 0444);
MODULE_PARM_DESC(
	mgmt,
	"PCI address (DDDD:BB:DD.F) of the card's management function, for a card whose functions the topology cannot pair; a port of another card ignores it, where its own HW_ID lets it tell; default: the function's own slot");

#define MANGO_CORE_MOD_AUTHOR "MangoBoost, Inc."
#define MANGO_CORE_MOD_DESC "MangoBoost core driver for BoostX cards"
#define MANGO_CORE_MOD_LICENSE "GPL v2"
#define MANGO_CORE_MOD_VERSION MANGO_DRV_VERSION "+" MANGO_BUILD_ID_STR

static int __init mango_core_mod_init(void)
{
	int err;

	mango_core_debugfs_register();

	err = mango_res_register();
	if (err < 0)
		goto unregister_debugfs;

	err = mango_core_dma_register();
	if (err < 0)
		goto unregister_res;

	err = mango_core_cdev_register();
	if (err < 0)
		goto unregister_dma;

	err = mango_core_pcie_register();
	if (err < 0)
		goto unregister_cdev;

	return 0;

unregister_cdev:
	mango_core_cdev_unregister();
unregister_dma:
	mango_core_dma_unregister();
unregister_res:
	mango_res_unregister();
unregister_debugfs:
	mango_core_debugfs_unregister();

	return err;
}

static void __exit mango_core_mod_exit(void)
{
	mango_core_pcie_unregister();
	mango_core_cdev_unregister();
	mango_core_dma_unregister();
	mango_compat_device_link_wait_removal();
	mango_res_unregister();
	mango_core_caution_registry_destroy();
	mango_core_debugfs_unregister();
}

MODULE_AUTHOR(MANGO_CORE_MOD_AUTHOR);
MODULE_DESCRIPTION(MANGO_CORE_MOD_DESC);
MODULE_LICENSE(MANGO_CORE_MOD_LICENSE);
MODULE_VERSION(MANGO_CORE_MOD_VERSION);

module_init(mango_core_mod_init);
module_exit(mango_core_mod_exit);
