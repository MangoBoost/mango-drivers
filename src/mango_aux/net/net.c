// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2023, MangoBoost, Inc. All rights reserved.
 */

#include "net.h"

#include <linux/module.h>

#include <monitor.h>
#include <smi_api.h>

#include "backend/bnic.h"

struct mango_net_dev *mango_net_alloc(struct mango_aux_dev *aux)
{
	struct mango_core_dev *core;
	struct mango_net_dev *net;

	core = aux->core;

	net = kzalloc(sizeof(*net), GFP_KERNEL);
	if (!net)
		return NULL;

	net->aux = aux;
	net->core = core;
	net->dev = core->dev;

	return net;
}

static int mango_net_thermal_alarm_cb(struct notifier_block *nb,
				      unsigned long action, void *data)
{
	struct mango_net_dev *net =
		container_of(nb, struct mango_net_dev, alarm_nb);
	struct smi_alarm_event *evt = data;

	if (action != SMI_ALARM_FPGA_OVER_TEMP &&
	    action != SMI_ALARM_ETH_OVER_TEMP)
		return NOTIFY_DONE;
	if (!evt || evt->action != SMI_ALARM_STATE_RAISED)
		return NOTIFY_DONE;
	if (evt->severity < SMI_ALARM_SEVERITY_CRIT)
		return NOTIFY_DONE;
	if (evt->addr.bus_type != SMI_BUS_TYPE_PCI)
		return NOTIFY_DONE;

	if (!mango_core_match_card(net->core, evt->addr.pci_dev))
		return NOTIFY_DONE;

	rtnl_lock();
	if (net->ndev && (net->ndev->flags & IFF_UP)) {
		pr_warn("%s: thermal protection: %s over-temp %s (%ldC) - link down, manual recovery required\n",
			netdev_name(net->ndev),
			action == SMI_ALARM_ETH_OVER_TEMP ? "ethernet" : "FPGA",
			evt->severity >= SMI_ALARM_SEVERITY_FATAL ? "fatal"
								  : "critical",
			evt->current_value);
		dev_change_flags(net->ndev, net->ndev->flags & ~IFF_UP, NULL);
	}
	rtnl_unlock();

	return NOTIFY_OK;
}

int mango_net_start(struct mango_net_dev *net)
{
	struct mango_core_dev *core = net->core;
	int err;

	err = bnic_open_device(net);
	if (err) {
		dev_err(core->dev, "Failed to open NIC device");
		return err;
	}

	net->alarm_nb.notifier_call = mango_net_thermal_alarm_cb;
	err = mango_core_monitor_register_alarm_notifier(net->core,
							 &net->alarm_nb);
	if (err)
		dev_warn(
			core->dev,
			"thermal alarm notifier register failed (%d); over-temp auto-down disabled\n",
			err);
	else
		net->alarm_nb_registered = true;

	return 0;
}

void mango_net_stop(struct mango_net_dev *net)
{
	if (net->alarm_nb_registered) {
		mango_core_monitor_unregister_alarm_notifier(net->core,
							     &net->alarm_nb);
		net->alarm_nb_registered = false;
	}

	bnic_close_device(net);
}

void mango_net_free(struct mango_net_dev *net)
{
	kfree(net);
}

int mango_net_cmd_handler(struct mango_aux_dev *aux, enum mango_aux_cmd cmd,
			  void *data)
{
	struct mango_net_dev *net = aux->dev;

	if (!net)
		return -ENODEV;

	switch (cmd) {
	case MANGO_AUX_CMD_RESET:
		break;
	case MANGO_AUX_CMD_SRIOV:
		return bnic_config_sriov(net, *((int *)data));
	case MANGO_AUX_CMD_FATAL:
		bnic_quiesce_fatal(net);
		break;
	default:
		dev_err(net->dev, "Unknown aux command: %d", cmd);
		return -ENOENT;
	}

	return 0;
}

int mango_net_dump_qpair(struct mango_net_dev *net, uint32_t qid)
{
	return bnic_dump_qpair(net, qid);
}
