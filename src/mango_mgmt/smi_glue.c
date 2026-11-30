// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/jiffies.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>

#include "dev.h"
#include "mango_dev.h"
#include "regmap.h"
#include "transport/transport.h"
#include "mango_mgmt_api.h"
#include "smi_glue.h"
#include "contract/smi/smi_abi_v2_kernel.h"
#include "smi_host.h"
#include "smi_platform.h"
#include "ethport/ethport.h"
#include "smi_top.h"
#include "core/smi_eeprom.h"
#include "core/smi_gate.h"
#include "core/smi_rpc.h"
#include "core/smi_sensor.h"

static bool smi_host_card_busy(struct device *dev)
{
	struct pf_dev_struct *pf_dev = get_pf_dev_entry(dev, PF_DEV_CACHE_DEV);
	bool busy = smi_pub_blocks_reset(pf_dev);

	put_pf_dev_entry(pf_dev);
	return busy;
}

const struct mango_dev_card_ops mango_mgmt_smi_card_ops = {
	.card_busy = smi_host_card_busy,
};

static void *smi_host_reset_fence(struct device *dev)
{
	return mango_dev_reset_fence(dev);
}

static void smi_host_reset_unfence(void *fence)
{
	mango_dev_reset_unfence(fence);
}

static const struct smi_reset_fence_ops smi_host_reset_fence_ops = {
	.begin = smi_host_reset_fence,
	.end = smi_host_reset_unfence,
};

static bool smi_host_reattach(struct device *dev)
{
	struct pci_dev *pdev;
	u16 cmd;

	if (!dev_is_pci(dev))
		return false;
	pdev = to_pci_dev(dev);

	if (pci_read_config_word(pdev, PCI_COMMAND, &cmd) || cmd == 0xffff ||
	    (cmd & PCI_COMMAND_MEMORY))
		return false;

	return mango_dev_report_health(pci_domain_nr(pdev->bus),
				       pdev->bus->number,
				       "card restarted: PCIe function reset",
				       NULL);
}

#define MGMT_SMI_RETRY_MS 2000
#define MGMT_SMI_REATTACH_MS (60 * MSEC_PER_SEC)

static struct pf_dev_struct *mango_mgmt_smi_locked(struct mango_mgmt_dev *mgmt)
{
	return rcu_dereference_protected(mgmt->smi,
					 lockdep_is_held(&mgmt->smi_lock));
}

static int mango_mgmt_smi_attach_locked(struct mango_mgmt_dev *mgmt,
					uint8_t reason)
{
	struct smi_cmd_resource_view view = { .stop = &mgmt->smi_stop };
	struct smi_init_data init = {
		.msg_view = &view,
		.transport_type = FW_IF_TYPE_GCQ,
		.fence_ops = &smi_host_reset_fence_ops,
		.reattach = smi_host_reattach,
		.attach_reason = reason,
	};
	struct pf_dev_struct *pf_dev;
	u64 len;
	int ret;

	ret = mango_mgmt_regmap_block(mgmt, MGMT_BLK_GCQ, &view.queue_base,
				      &len);
	if (ret)
		return ret;
	view.queue_size = len;

	ret = mango_mgmt_regmap_block(mgmt, MGMT_BLK_GCQ_PAYLOAD,
				      &view.payload_base, &len);
	if (ret)
		return ret;
	view.payload_size = len;

	pf_dev = smi_device_init(mgmt->dev, &init);
	if (IS_ERR(pf_dev))
		return PTR_ERR(pf_dev);

	if (!mgmt->ethports) {
		struct mango_mgmt_ethport_set *set =
			mango_mgmt_ethport_set_create(
				mgmt->dev,
				mango_mgmt_regmap_has(mgmt, MGMT_BLK_DCMAC)
					? &mango_mgmt_ethport_layout_dcmac_2x200g
					: &mango_mgmt_ethport_layout_links,
				pf_dev, false);

		if (IS_ERR(set)) {
			smi_device_remove(pf_dev);
			return PTR_ERR(set);
		}
		mgmt->ethports = set;
	}
	rcu_assign_pointer(mgmt->smi, pf_dev);
	return 0;
}

static void mango_mgmt_smi_ports_attach(struct mango_mgmt_dev *mgmt)
{
	struct pf_dev_struct *pf_dev = mango_mgmt_smi_locked(mgmt);
	void __iomem *win;
	u64 len;

	if (mango_mgmt_regmap_block(mgmt, MGMT_BLK_DCMAC, &win, &len)) {
		win = NULL;
		len = 0;
	}
	mango_mgmt_ethport_set_attach(mgmt->ethports, pf_dev, win, len);
	smi_device_announce(pf_dev);
}

static void mango_mgmt_smi_session_drop_locked(struct mango_mgmt_dev *mgmt)
{
	struct pf_dev_struct *pf_dev = mango_mgmt_smi_locked(mgmt);

	if (!pf_dev)
		return;
	RCU_INIT_POINTER(mgmt->smi, NULL);
	synchronize_rcu();
	mango_mgmt_ethport_set_block(mgmt->ethports);
	smi_device_close(pf_dev);
	mango_mgmt_ethport_set_detach(mgmt->ethports);
	smi_device_remove(pf_dev);
}

static void mango_mgmt_smi_reattach(struct work_struct *work)
{
	struct mango_mgmt_dev *mgmt = container_of(
		to_delayed_work(work), struct mango_mgmt_dev, smi_work);
	int ret;

	mutex_lock(&mgmt->smi_lock);
	if (READ_ONCE(mgmt->smi_stop))
		goto out;
	mango_mgmt_smi_session_drop_locked(mgmt);
	ret = mango_mgmt_smi_attach_locked(mgmt, SMI_ATTACH_RESET);
	if (!ret && smi_pf_dev_ready(mango_mgmt_smi_locked(mgmt))) {
		mango_mgmt_smi_ports_attach(mgmt);
		dev_info(mgmt->dev, "SMI re-attached");
		goto out;
	}
	if (READ_ONCE(mgmt->smi_stop))
		goto out;
	if (time_before(jiffies,
			mgmt->smi_since +
				msecs_to_jiffies(MGMT_SMI_REATTACH_MS))) {
		queue_delayed_work(system_unbound_wq, &mgmt->smi_work,
				   msecs_to_jiffies(MGMT_SMI_RETRY_MS));
		goto out;
	}
	if (!ret)
		mango_mgmt_smi_ports_attach(mgmt);
	dev_err(mgmt->dev, "SMI re-attach failed (%d): rebind to recover",
		ret ?: -ENODEV);
out:
	mutex_unlock(&mgmt->smi_lock);
}

void mango_mgmt_smi_setup(struct mango_mgmt_dev *mgmt)
{
	mutex_init(&mgmt->smi_lock);
	INIT_DELAYED_WORK(&mgmt->smi_work, mango_mgmt_smi_reattach);
}

int mango_mgmt_smi_attach(struct mango_mgmt_dev *mgmt)
{
	int ret;

	mutex_lock(&mgmt->smi_lock);
	ret = mango_mgmt_smi_attach_locked(mgmt, SMI_ATTACH_BIND);
	if (!ret)
		mango_mgmt_smi_ports_attach(mgmt);
	mutex_unlock(&mgmt->smi_lock);
	return ret;
}

void mango_mgmt_smi_quiesce(struct mango_mgmt_dev *mgmt, bool failed)
{
	struct pf_dev_struct *pf_dev;

	WRITE_ONCE(mgmt->smi_stop, true);
	cancel_delayed_work_sync(&mgmt->smi_work);
	mutex_lock(&mgmt->smi_lock);
	pf_dev = mango_mgmt_smi_locked(mgmt);
	smi_device_hold_reattach(pf_dev);
	if (failed)
		smi_device_quiesce(pf_dev);
	mango_mgmt_smi_session_drop_locked(mgmt);
	mutex_unlock(&mgmt->smi_lock);
}

void mango_mgmt_smi_detach(struct mango_mgmt_dev *mgmt)
{
	mango_mgmt_smi_quiesce(mgmt, false);
	mango_mgmt_ethport_set_destroy(mgmt->ethports);
	mgmt->ethports = NULL;
}

int mango_mgmt_smi_try_shut(struct mango_mgmt_dev *mgmt)
{
	int ret;

	if (!mutex_trylock(&mgmt->smi_lock))
		return -EBUSY;
	ret = smi_gate_try_shut(mango_mgmt_smi_locked(mgmt));
	if (!ret)
		WRITE_ONCE(mgmt->smi_stop, true);
	mutex_unlock(&mgmt->smi_lock);
	return ret;
}

void mango_mgmt_smi_resume(struct mango_mgmt_dev *mgmt)
{
	if (mgmt->desc->smi == MGMT_SMI_NONE)
		return;
	mutex_lock(&mgmt->smi_lock);
	WRITE_ONCE(mgmt->smi_stop, false);
	mgmt->smi_since = jiffies;
	mod_delayed_work(system_unbound_wq, &mgmt->smi_work, 0);
	mutex_unlock(&mgmt->smi_lock);
}

struct device *mango_mgmt_smi_platform_device(void)
{
	struct device_node *np =
		of_find_compatible_node(NULL, NULL, COMPAT_PLT_MB_SMI);
	struct platform_device *pdev = np ? of_find_device_by_node(np) : NULL;

	of_node_put(np);
	return pdev ? &pdev->dev : NULL;
}
EXPORT_SYMBOL_GPL(mango_mgmt_smi_platform_device);

static int mango_mgmt_smi_platform_attach(struct device *dev,
					  struct pf_dev_struct *pf_dev,
					  void **ctx)
{
	struct resource *res = platform_get_resource_byname(
		to_platform_device(dev), IORESOURCE_MEM, "dcmac");
	struct mango_mgmt_ethport_set *set;
	void __iomem *win = NULL;

	if (res) {
		win = devm_ioremap(dev, res->start, resource_size(res));
		if (!win)
			return -ENOMEM;
	}
	set = mango_mgmt_ethport_set_create(
		dev,
		win ? &mango_mgmt_ethport_layout_dcmac_2x200g
		    : &mango_mgmt_ethport_layout_links,
		pf_dev, true);
	if (IS_ERR(set))
		return PTR_ERR(set);
	mango_mgmt_ethport_set_attach(set, pf_dev, win,
				      res ? resource_size(res) : 0);
	*ctx = set;
	return 0;
}

static void mango_mgmt_smi_platform_detach(void *ctx)
{
	mango_mgmt_ethport_set_destroy(ctx);
}

const struct smi_host_ops mango_mgmt_smi_host_ops = {
	.attach = mango_mgmt_smi_platform_attach,
	.detach = mango_mgmt_smi_platform_detach,
	.port_set = mango_mgmt_ethport_host_set,
};

static struct pf_dev_struct *mango_mgmt_smi_get(struct mango_mgmt_dev *mgmt)
{
	struct pf_dev_struct *pf_dev;

	rcu_read_lock();
	pf_dev = smi_pf_dev_get(rcu_dereference(mgmt->smi));
	rcu_read_unlock();
	if (pf_dev)
		return pf_dev;

	return smi_pf_dev_of_addr(mgmt->transport->get_mgmt_addr(mgmt));
}

int mango_mgmt_smi_dev_board_info(struct mango_mgmt_dev *mgmt,
				  enum smi_board_info type, u8 *buf, size_t len)
{
	struct pf_dev_struct *pf_dev = mango_mgmt_smi_get(mgmt);
	int ret;

	if (!pf_dev)
		return -ENODEV;

	ret = smi_pf_dev_board_info(pf_dev, type, buf, len);
	put_pf_dev_entry(pf_dev);
	return ret;
}

int mango_mgmt_smi_dev_sensor(struct mango_mgmt_dev *mgmt,
			      enum smi_sensor_type type,
			      struct smi_sensor_report *out)
{
	struct pf_dev_struct *pf_dev = mango_mgmt_smi_get(mgmt);
	int ret;

	if (!pf_dev)
		return -ENODEV;

	ret = smi_pf_dev_sensor(pf_dev, type, out);
	put_pf_dev_entry(pf_dev);
	return ret;
}

int mango_mgmt_smi_dev_eeprom_read(struct mango_mgmt_dev *mgmt, u8 *buf,
				   u16 len, u8 offset)
{
	struct pf_dev_struct *pf_dev = mango_mgmt_smi_get(mgmt);
	int ret;

	if (!pf_dev)
		return -ENODEV;

	ret = smi_pf_dev_eeprom_read(pf_dev, buf, len, offset);
	put_pf_dev_entry(pf_dev);
	return ret;
}

int mango_mgmt_smi_dev_eeprom_write(struct mango_mgmt_dev *mgmt, u8 *buf,
				    u16 len, u8 offset)
{
	struct pf_dev_struct *pf_dev = mango_mgmt_smi_get(mgmt);
	int ret;

	if (!pf_dev)
		return -ENODEV;

	ret = smi_pf_dev_eeprom_write(pf_dev, buf, len, offset);
	put_pf_dev_entry(pf_dev);
	return ret;
}

int mango_mgmt_smi_dev_eeprom_update(struct mango_mgmt_dev *mgmt, u8 offset,
				     u8 mask, u8 bits)
{
	struct pf_dev_struct *pf_dev = mango_mgmt_smi_get(mgmt);
	int ret;

	if (!pf_dev)
		return -ENODEV;

	ret = smi_pf_dev_eeprom_update(pf_dev, offset, mask, bits);
	put_pf_dev_entry(pf_dev);
	return ret;
}
