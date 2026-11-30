// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/module.h>

#include "contract/smi/smi_abi.h"

#include "smi_boot.h"
#include "smi_rpmsg_glue.h"

#ifdef CONFIG_OF
#include <linux/rpmsg.h>

static struct smi_rpmsg_chan smi_rpmsg_chan;

struct smi_rpmsg_chan *smi_rpmsg_channel(void)
{
	return &smi_rpmsg_chan;
}

static int smi_rpmsg_cb(struct rpmsg_device *rpdev, void *data, int len,
			void *priv, u32 src)
{
	dev_dbg(&rpdev->dev, "smi_rpmsg_cb(len=%d): %*ph\n", len, len,
		(char *)data);

	fw_if_rpmsg_rx_push((const uint8_t *)data, (uint32_t)len);

	return 0;
}

static int smi_rpmsg_probe(struct rpmsg_device *rpdev)
{
	const struct smi_boot_dialect *dialect =
		smi_boot_rpmsg_dialect(rpdev->id.name);

	dev_info(&rpdev->dev, "[RPMsg] Channel bound... src: 0x%x, dst: 0x%x\n",
		 rpdev->src, rpdev->dst);

	if (!dialect)
		return -ENODEV;
	smi_rpmsg_chan_up(&smi_rpmsg_chan, rpdev, dialect);

	return 0;
}

static void smi_rpmsg_remove(struct rpmsg_device *rpdev)
{
	dev_info(&rpdev->dev, "[RPMsg] Channel unbound\n");
	smi_rpmsg_chan_down(&smi_rpmsg_chan, rpdev);
}

static struct rpmsg_device_id smi_rpmsg_id_table[] = {
	{ .name = SMI_RPMSG_EPT_NAME_SMID },
	{},
};
MODULE_DEVICE_TABLE(rpmsg, smi_rpmsg_id_table);

static struct rpmsg_driver smi_rpmsg_driver = {
	.drv.name = "smi_rpmsg_drv",
	.id_table = smi_rpmsg_id_table,
	.probe = smi_rpmsg_probe,
	.callback = smi_rpmsg_cb,
	.remove = smi_rpmsg_remove,
};

int smi_rpmsg_driver_init(void)
{
	smi_rpmsg_chan_init(&smi_rpmsg_chan);
	return register_rpmsg_driver(&smi_rpmsg_driver);
}

void smi_rpmsg_driver_exit(void)
{
	unregister_rpmsg_driver(&smi_rpmsg_driver);
}

#else

int smi_rpmsg_driver_init(void)
{
	return 0;
}
void smi_rpmsg_driver_exit(void)
{
}

#endif
