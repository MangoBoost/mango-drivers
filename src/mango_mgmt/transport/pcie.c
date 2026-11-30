// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#include <linux/bitops.h>
#include <linux/module.h>
#include <linux/pci.h>
#include <linux/delay.h>
#include <mango_compat/pm.h>
#if __has_include(<linux/unaligned.h>)
#include <linux/unaligned.h>
#else
#include <asm/unaligned.h>
#endif

#include "dev.h"
#include "mango_mgmt_api.h"
#include "regmap.h"
#include "smi/smi_name.h"
#include "mpipe/hw.h"
#include "pcie.h"
#include "transport/transport.h"
#include "../frontend.h"

#define MAX_PCIE_BAR (6)

#define TO_PCIE_DATA(mgmt)                                                     \
	((struct mango_mgmt_pcie_data *)mgmt->transport->data)

#define MPIPE_MSIX_HOST_TX_VEC 1
#define MPIPE_MSIX_HOST_RX_VEC 2
#define MPIPE_MSIX_MIN_VECS 8

#define MANGO_MGMT_GCQ_MAX_READ_REQUEST 512

static const struct mango_mgmt_desc mango_mgmt_desc_mgmt_v2 = {
	.regmap = &mango_mgmt_regmap_pcie_v2,
	.side = MGMT_SIDE_HOST,
	.smi = MGMT_SMI_GCQ,
	.irq_mode = MANGO_MGMT_IRQ_MODE_MSIX,
	.role = "mgmt",
	.msix_tx_vec = MPIPE_MSIX_HOST_TX_VEC,
	.msix_rx_vec = MPIPE_MSIX_HOST_RX_VEC,
};

static const struct pci_device_id mango_mgmt_pcie_table[] = {
	{ PCI_DEVICE(PCI_VENDOR_ID_MANGOBOOST, MANGO_HW_PCI_DEVICE_MGMT_V2),
	  .driver_data = (kernel_ulong_t)&mango_mgmt_desc_mgmt_v2 },
	{}
};
MODULE_DEVICE_TABLE(pci, mango_mgmt_pcie_table);

static const struct pci_device_id mango_smi_pcie_table[] = { {} };

struct mango_mgmt_pcie_data {
	struct mango_mgmt_transport transport;
	struct pci_dev *pdev;

	void __iomem *bar[MAX_PCIE_BAR];
	u64 bar_addr[MAX_PCIE_BAR];
	size_t bar_size[MAX_PCIE_BAR];

	struct msix_entry *msix;

	enum mango_mgmt_irq_mode irq_mode;

	int msix_tx_vec;
	int msix_rx_vec;

	char mgmt_addr[18];
	u8 mgmt_addr_bin[5];
};

static irqreturn_t mango_mgmt_msix_tx_handler(int irq, void *arg)
{
	mango_mgmt_mpipe_hw_tx_irq(arg);
	return IRQ_HANDLED;
}

static irqreturn_t mango_mgmt_msix_rx_handler(int irq, void *arg)
{
	mango_mgmt_mpipe_hw_rx_irq(arg);
	return IRQ_HANDLED;
}

static irqreturn_t mango_mgmt_legacy_intr_handler(int irq, void *arg)
{
	struct mango_mgmt_pcie_data *data = arg;

	mango_mgmt_mpipe_hw_irq_handler(data->transport.mgmt);
	return IRQ_HANDLED;
}

static void mango_mgmt_msix_teardown(struct mango_mgmt_dev *mgmt)
{
	struct mango_mgmt_pcie_data *data;

	if (!mgmt || !mgmt->transport || !mgmt->transport->data) {
		pr_warn("Invalid mgmt or transport data\n");
		return;
	}

	data = TO_PCIE_DATA(mgmt);
	if (!data) {
		dev_warn(mgmt->dev, "Failed to get PCIe data");
		return;
	}

	if (data->msix) {
		usleep_range(1000, 2000);

		irq_set_affinity_hint(data->msix[data->msix_tx_vec].vector,
				      NULL);
		irq_set_affinity_hint(data->msix[data->msix_rx_vec].vector,
				      NULL);
		free_irq(data->msix[data->msix_tx_vec].vector, mgmt);
		free_irq(data->msix[data->msix_rx_vec].vector, mgmt);

		pci_disable_msix(data->pdev);
		kfree(data->msix);
	}

	if (data) {
		data->msix = NULL;
		data->irq_mode = MANGO_MGMT_IRQ_MODE_NONE;
	}
}

static int mango_mgmt_legacy_setup(struct mango_mgmt_dev *mgmt)
{
	struct mango_mgmt_pcie_data *data = TO_PCIE_DATA(mgmt);
	struct pci_dev *pdev = data->pdev;
	struct device *dev = mgmt->dev;
	int err;

	if (!pdev->irq)
		return -ENODEV;

	err = request_irq(pdev->irq, mango_mgmt_legacy_intr_handler,
			  IRQF_SHARED, "mango-mgmt-legacy", data);
	if (err < 0) {
		dev_err(dev, "Failed to register legacy IRQ handler: %d", err);
		return err;
	}

	data->irq_mode = MANGO_MGMT_IRQ_MODE_LEGACY;

	dev_info(dev, "Legacy interrupt setup completed (IRQ %d)", pdev->irq);
	return 1;
}

static void mango_mgmt_legacy_teardown(struct mango_mgmt_dev *mgmt)
{
	struct mango_mgmt_pcie_data *data = TO_PCIE_DATA(mgmt);
	struct pci_dev *pdev = data->pdev;

	if (data->irq_mode == MANGO_MGMT_IRQ_MODE_LEGACY && pdev->irq) {
		free_irq(pdev->irq, data);
		data->irq_mode = MANGO_MGMT_IRQ_MODE_NONE;
	}
}

static int mango_mgmt_msix_setup(struct mango_mgmt_dev *mgmt)
{
	struct mango_mgmt_pcie_data *data = TO_PCIE_DATA(mgmt);
	struct pci_dev *pdev = data->pdev;
	struct device *dev = mgmt->dev;
	int num_vecs;

	data->msix_tx_vec = mgmt->desc->msix_tx_vec;
	data->msix_rx_vec = mgmt->desc->msix_rx_vec;

	num_vecs = pci_msix_vec_count(pdev);
	if (num_vecs < 0) {
		dev_info(dev, "No MSI-X capability; trying INTx");
		return num_vecs;
	}
	if (num_vecs < MPIPE_MSIX_MIN_VECS) {
		dev_info(dev,
			 "Need %d MSI-X vectors, %d available; trying INTx",
			 MPIPE_MSIX_MIN_VECS, num_vecs);
		return -ENOSPC;
	}

	{
		struct msix_entry *msix;
		int i, err, node;

		num_vecs = MPIPE_MSIX_MIN_VECS;
		msix = kzalloc(sizeof(*msix) * num_vecs, GFP_KERNEL);
		if (!msix)
			return -ENOMEM;

		for (i = 0; i < num_vecs; i++)
			msix[i].entry = i;

		err = pci_enable_msix_range(pdev, msix, num_vecs, num_vecs);
		if (err != num_vecs) {
			dev_err(mgmt->dev, "Failed to enable MSI-X vectors: %d",
				err);
			kfree(msix);
			return err < 0 ? err : -ENOSPC;
		}

		data->msix = msix;

		err = request_irq(msix[data->msix_tx_vec].vector,
				  mango_mgmt_msix_tx_handler, 0,
				  "mango-mgmt-tx", mgmt);
		if (err < 0) {
			dev_err(mgmt->dev,
				"Failed to register TX IRQ handler: %d", err);
			goto fail;
		}

		err = request_irq(msix[data->msix_rx_vec].vector,
				  mango_mgmt_msix_rx_handler, 0,
				  "mango-mgmt-rx", mgmt);
		if (err < 0) {
			dev_err(mgmt->dev,
				"Failed to register RX IRQ handler: %d", err);
			free_irq(msix[data->msix_tx_vec].vector, mgmt);
			goto fail;
		}

		node = dev_to_node(mgmt->dev);
		if (node >= 0) {
			const struct cpumask *mask = cpumask_of_node(node);

			irq_set_affinity_hint(msix[data->msix_tx_vec].vector,
					      mask);
			irq_set_affinity_hint(msix[data->msix_rx_vec].vector,
					      mask);
		}

		data->irq_mode = MANGO_MGMT_IRQ_MODE_MSIX;

		dev_info(
			dev,
			"MSI-X: TX on vector %d, RX on vector %d (NUMA node %d)",
			data->msix_tx_vec, data->msix_rx_vec, node);
		return num_vecs;

	fail:
		pci_disable_msix(data->pdev);
		kfree(data->msix);
		data->msix = NULL;
		return err;
	}
}

static enum mango_mgmt_irq_mode
mango_mgmt_pcie_get_irq_mode(struct mango_mgmt_dev *mgmt)
{
	if (mango_mgmt_irq_mode >= MANGO_MGMT_IRQ_MODE_NONE &&
	    mango_mgmt_irq_mode <= MANGO_MGMT_IRQ_MODE_POLLING)
		return (enum mango_mgmt_irq_mode)mango_mgmt_irq_mode;

	return mgmt->desc->irq_mode;
}

static int mango_mgmt_pcie_irq_setup(struct mango_mgmt_dev *mgmt)
{
	struct mango_mgmt_pcie_data *data = TO_PCIE_DATA(mgmt);
	struct device *dev = mgmt->dev;
	int ret;

	data->irq_mode = mango_mgmt_pcie_get_irq_mode(mgmt);

	if (data->irq_mode == MANGO_MGMT_IRQ_MODE_POLLING ||
	    data->irq_mode == MANGO_MGMT_IRQ_MODE_NONE) {
		dev_info(dev, "Polling mode");
		data->irq_mode = MANGO_MGMT_IRQ_MODE_POLLING;
		return 0;
	}

	if (data->irq_mode != MANGO_MGMT_IRQ_MODE_LEGACY) {
		ret = mango_mgmt_msix_setup(mgmt);
		if (ret >= 0)
			return ret;
	}

	ret = mango_mgmt_legacy_setup(mgmt);
	if (ret >= 0)
		return ret;

	data->irq_mode = MANGO_MGMT_IRQ_MODE_POLLING;
	dev_info(dev, "Polling mode: no interrupt in service (%d)", ret);
	return 0;
}

static void mango_mgmt_pcie_irq_teardown(struct mango_mgmt_dev *mgmt)
{
	struct mango_mgmt_pcie_data *data = TO_PCIE_DATA(mgmt);

	switch (data->irq_mode) {
	case MANGO_MGMT_IRQ_MODE_MSIX:
		mango_mgmt_msix_teardown(mgmt);
		break;
	case MANGO_MGMT_IRQ_MODE_LEGACY:
		mango_mgmt_legacy_teardown(mgmt);
		break;
	case MANGO_MGMT_IRQ_MODE_POLLING:
		data->irq_mode = MANGO_MGMT_IRQ_MODE_NONE;
		break;
	default:
		break;
	}
}

static void mango_mgmt_pcie_unmap_bars(struct mango_mgmt_pcie_data *data)
{
	int i;

	for (i = 0; i < MAX_PCIE_BAR; i++) {
		if (!data->bar[i])
			continue;
		pci_iounmap(data->pdev, data->bar[i]);
		data->bar[i] = NULL;
	}
}

static int mango_mgmt_pcie_init(struct mango_mgmt_dev *mgmt)
{
	struct mango_mgmt_pcie_data *data = TO_PCIE_DATA(mgmt);
	struct pci_dev *pdev = data->pdev;
	struct device *dev = mgmt->dev;
	unsigned long bars = mango_mgmt_regmap_region_mask(mgmt->desc->regmap);
	int i, err;

	err = pci_enable_device(pdev);
	if (err) {
		dev_err(dev, "Failed to enable PCIe device: %d", err);
		return err;
	}

	err = pci_request_regions(pdev, MANGO_MGMT_NAME);
	if (err) {
		dev_err(dev, "Failed to request PCI regions: %d", err);
		goto disable_device;
	}

	err = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(64));
	if (err) {
		dev_err(dev, "Failed to set DMA mask: %d", err);
		goto release_regions;
	}

	pci_set_master(pdev);

	for_each_set_bit (i, &bars, MAX_PCIE_BAR) {
		void __iomem *regs;

		if (!(pci_resource_flags(pdev, i) & IORESOURCE_MEM) ||
		    !pci_resource_len(pdev, i)) {
			dev_err(dev, "BAR%d not assigned", i);
			err = -ENODEV;
			goto unmap_bars;
		}

		regs = pci_iomap(pdev, i, 0);
		if (!regs) {
			dev_err(dev, "BAR%d map failed", i);
			err = -ENOMEM;
			goto unmap_bars;
		}

		data->bar[i] = regs;
		data->bar_addr[i] = pci_resource_start(pdev, i);
		data->bar_size[i] = pci_resource_len(pdev, i);
		dev_info(dev, "BAR[%d]: 0x%llx (size: 0x%zx)", i,
			 data->bar_addr[i], data->bar_size[i]);
	}

	err = mango_mgmt_regmap_validate(mgmt);
	if (err)
		goto unmap_bars;

	if (mgmt->desc->smi == MGMT_SMI_GCQ &&
	    pcie_get_readrq(pdev) > MANGO_MGMT_GCQ_MAX_READ_REQUEST) {
		err = pcie_set_readrq(pdev, MANGO_MGMT_GCQ_MAX_READ_REQUEST);
		if (err) {
			dev_err(dev, "Failed to cap the read request: %d", err);
			goto unmap_bars;
		}
	}

	pci_save_state(pdev);

	return 0;

unmap_bars:
	mango_mgmt_pcie_unmap_bars(data);
release_regions:
	pci_release_regions(pdev);
disable_device:
	pci_disable_device(pdev);
	return err;
}

static void mango_mgmt_pcie_fini(struct mango_mgmt_dev *mgmt)
{
	struct mango_mgmt_pcie_data *data = TO_PCIE_DATA(mgmt);

	mango_mgmt_pcie_unmap_bars(data);
	pci_release_regions(data->pdev);
	pci_disable_device(data->pdev);
}

static int mango_mgmt_pcie_region_get(struct mango_mgmt_dev *mgmt, u32 idx,
				      struct mango_mgmt_region *region)
{
	struct mango_mgmt_pcie_data *data = TO_PCIE_DATA(mgmt);

	if (idx >= MAX_PCIE_BAR || !data->bar[idx])
		return -ENODEV;

	region->base = data->bar[idx];
	region->phys = data->bar_addr[idx];
	region->size = data->bar_size[idx];
	return 0;
}

static const char *
mango_mgmt_pcie_get_mgmt_addr(struct mango_mgmt_dev *mgmt_dev);
static const u8 *
mango_mgmt_pcie_get_mgmt_addr_bin(struct mango_mgmt_dev *mgmt_dev, int *len);

static int mango_mgmt_pcie_settle(struct pci_dev *pdev, int err)
{
	if (err == -EPROBE_DEFER)
		return err;
	dev_warn(&pdev->dev, "setup failed (%d), bound without service\n", err);
	return 0;
}

static int mango_mgmt_pcie_probe(struct pci_dev *pdev,
				 const struct pci_device_id *id)
{
	struct mango_mgmt_dev *mgmt;
	struct mango_mgmt_pcie_data *data;
	struct mango_mgmt_transport *transport;
	int err;

	data = kzalloc(sizeof(*data), GFP_KERNEL);
	if (!data)
		return mango_mgmt_pcie_settle(pdev, -ENOMEM);

	data->pdev = pdev;
	snprintf(data->mgmt_addr, sizeof(data->mgmt_addr),
		 MANGO_MGMT_PCIE_ADDR_PREFIX "%04x:%02x:%02x.%x",
		 pci_domain_nr(pdev->bus), pdev->bus->number,
		 PCI_SLOT(pdev->devfn), PCI_FUNC(pdev->devfn));

	data->mgmt_addr_bin[0] = 0x01;
	put_unaligned_be16(pci_domain_nr(pdev->bus), &data->mgmt_addr_bin[1]);
	data->mgmt_addr_bin[3] = pdev->bus->number;
	data->mgmt_addr_bin[4] = pdev->devfn;

	transport = &data->transport;
	transport->data = data;
	transport->init = mango_mgmt_pcie_init;
	transport->fini = mango_mgmt_pcie_fini;
	transport->region_get = mango_mgmt_pcie_region_get;
	transport->irq_setup = mango_mgmt_pcie_irq_setup;
	transport->irq_teardown = mango_mgmt_pcie_irq_teardown;
	transport->get_mgmt_addr = mango_mgmt_pcie_get_mgmt_addr;
	transport->get_mgmt_addr_bin = mango_mgmt_pcie_get_mgmt_addr_bin;

	mgmt = mango_mgmt_dev_alloc(
		&pdev->dev, transport,
		(const struct mango_mgmt_desc *)id->driver_data);
	if (IS_ERR(mgmt)) {
		err = PTR_ERR(mgmt);
		goto free_data;
	}

	pci_set_drvdata(pdev, mgmt);

	err = mango_mgmt_frontend_init_device(mgmt);
	if (err)
		goto free_mgmt;

	return 0;

free_mgmt:
	mango_mgmt_dev_free(mgmt);
	pci_set_drvdata(pdev, NULL);
free_data:
	kfree(data);
	return mango_mgmt_pcie_settle(pdev, err);
}

static void mango_mgmt_pcie_remove(struct pci_dev *pdev)
{
	struct mango_mgmt_dev *mgmt = pci_get_drvdata(pdev);
	struct mango_mgmt_transport *transport;
	struct mango_mgmt_pcie_data *data;

	if (!mgmt)
		return;

	transport = mgmt->transport;
	data = transport ? transport->data : NULL;

	pci_set_drvdata(pdev, NULL);

	mango_mgmt_frontend_cleanup_device(mgmt);
	mango_mgmt_dev_free(mgmt);

	kfree(data);
}

static void mango_mgmt_pcie_quiesce(struct pci_dev *pdev, bool failed)
{
	struct mango_mgmt_dev *mgmt = pci_get_drvdata(pdev);

	if (!mgmt)
		return;
	mango_mgmt_frontend_quiesce(mgmt, failed);
	pci_clear_master(pdev);
}

static void mango_mgmt_pcie_reset_prepare(struct pci_dev *pdev)
{
	mango_mgmt_pcie_quiesce(pdev, false);
}

static void mango_mgmt_pcie_shutdown(struct pci_dev *pdev)
{
	if (!pci_get_drvdata(pdev))
		return;

	dev_info(&pdev->dev, "Shutting down MangoBoost Management device");
	mango_mgmt_pcie_quiesce(pdev, false);
	dev_info(&pdev->dev, "MangoBoost Management device shutdown completed");
}

static struct pci_driver mango_mgmt_pcie_driver;

const struct mango_mgmt_desc *mango_mgmt_pcie_match(struct pci_dev *pdev)
{
	const struct pci_device_id *id =
		pci_match_id(mango_mgmt_pcie_table, pdev);

	return id ? (const struct mango_mgmt_desc *)id->driver_data : NULL;
}

bool mango_mgmt_pcie_manages(struct pci_dev *pdev)
{
	return mango_mgmt_pcie_match(pdev) != NULL;
}
EXPORT_SYMBOL_GPL(mango_mgmt_pcie_manages);

enum mango_mgmt_service_state
mango_mgmt_pcie_service_locked(struct pci_dev *pdev)
{
	const struct device_driver *drv = pdev->dev.driver;

	if (!mango_mgmt_pcie_match(pdev))
		return MANGO_MGMT_SVC_NONE;
	if (!drv)
		return MANGO_MGMT_SVC_UNBOUND;
	if (drv != &mango_mgmt_pcie_driver.driver)
		return MANGO_MGMT_SVC_FOREIGN;
	return pci_get_drvdata(pdev) ? MANGO_MGMT_SVC_READY
				     : MANGO_MGMT_SVC_DEAD;
}

enum mango_mgmt_service_state mango_mgmt_pcie_service(struct pci_dev *pdev)
{
	enum mango_mgmt_service_state s;

	device_lock(&pdev->dev);
	s = mango_mgmt_pcie_service_locked(pdev);
	device_unlock(&pdev->dev);
	return s;
}
EXPORT_SYMBOL_GPL(mango_mgmt_pcie_service);

bool mango_mgmt_pcie_is_mgmt(struct pci_dev *pdev)
{
	const struct mango_mgmt_desc *desc = mango_mgmt_pcie_match(pdev);

	return desc && !strcmp(desc->role, "mgmt");
}
EXPORT_SYMBOL_GPL(mango_mgmt_pcie_is_mgmt);

bool mango_mgmt_pcie_is_soc(struct pci_dev *pdev)
{
	return false;
}
EXPORT_SYMBOL_GPL(mango_mgmt_pcie_is_soc);

static const char *
mango_mgmt_pcie_get_mgmt_addr(struct mango_mgmt_dev *mgmt_dev)
{
	struct mango_mgmt_pcie_data *data = TO_PCIE_DATA(mgmt_dev);
	return data->mgmt_addr;
}

static const u8 *
mango_mgmt_pcie_get_mgmt_addr_bin(struct mango_mgmt_dev *mgmt_dev, int *len)
{
	struct mango_mgmt_pcie_data *data = TO_PCIE_DATA(mgmt_dev);

	*len = sizeof(data->mgmt_addr_bin);
	return data->mgmt_addr_bin;
}

static pci_ers_result_t
mango_mgmt_pcie_error_detected(struct pci_dev *pdev, pci_channel_state_t state)
{
	dev_warn(&pdev->dev, "mgmt: PCIe error detected (state %u)", state);

	if (state == pci_channel_io_perm_failure)
		return PCI_ERS_RESULT_DISCONNECT;

	mango_mgmt_pcie_quiesce(pdev, state != pci_channel_io_normal);
	return PCI_ERS_RESULT_CAN_RECOVER;
}

static pci_ers_result_t mango_mgmt_pcie_slot_reset(struct pci_dev *pdev)
{
	if (!pci_get_drvdata(pdev))
		return PCI_ERS_RESULT_RECOVERED;

	if (pci_enable_device(pdev)) {
		dev_err(&pdev->dev, "mgmt: slot_reset: failed to re-enable");
		return PCI_ERS_RESULT_DISCONNECT;
	}
	pci_restore_state(pdev);
	pci_save_state(pdev);
	return PCI_ERS_RESULT_RECOVERED;
}

static void mango_mgmt_pcie_resume(struct pci_dev *pdev)
{
	struct mango_mgmt_dev *mgmt = pci_get_drvdata(pdev);

	if (!mgmt)
		return;

	dev_info(&pdev->dev, "mgmt: resuming after reset");
	pci_set_master(pdev);
	if (mango_mgmt_frontend_resume(mgmt))
		dev_err(&pdev->dev, "mgmt: MPIPE did not come back");
}

static const struct pci_error_handlers mango_mgmt_pcie_err_handlers = {
	.error_detected = mango_mgmt_pcie_error_detected,
	.slot_reset = mango_mgmt_pcie_slot_reset,
	.resume = mango_mgmt_pcie_resume,
	.reset_prepare = mango_mgmt_pcie_reset_prepare,
	.reset_done = mango_mgmt_pcie_resume,
};

static int __maybe_unused mango_mgmt_pcie_suspend(struct device *dev)
{
	struct mango_mgmt_dev *mgmt = dev_get_drvdata(dev);

	if (mgmt && mango_mgmt_frontend_try_shut(mgmt))
		return -EBUSY;
	mango_mgmt_pcie_quiesce(to_pci_dev(dev), false);
	return 0;
}

static int __maybe_unused mango_mgmt_pcie_pm_resume(struct device *dev)
{
	mango_mgmt_pcie_resume(to_pci_dev(dev));
	return 0;
}

static MANGO_COMPAT_DEFINE_SIMPLE_DEV_PM_OPS(mango_mgmt_pcie_pm,
					     mango_mgmt_pcie_suspend,
					     mango_mgmt_pcie_pm_resume);

static struct pci_driver mango_mgmt_pcie_driver = {
	.name = MANGO_MGMT_NAME,
	.id_table = mango_mgmt_pcie_table,
	.probe = mango_mgmt_pcie_probe,
	.remove = mango_mgmt_pcie_remove,
	.shutdown = mango_mgmt_pcie_shutdown,
	.err_handler = &mango_mgmt_pcie_err_handlers,
	.driver.pm = mango_compat_pm_sleep_ptr(&mango_mgmt_pcie_pm),
	.groups = smi_driver_groups,
};

static struct pci_driver mango_smi_pcie_driver = {
	.name = SMI_NAME,
	.id_table = mango_smi_pcie_table,
	.groups = smi_driver_groups,
};

int mango_mgmt_pcie_register(void)
{
	return pci_register_driver(&mango_mgmt_pcie_driver);
}

void mango_mgmt_pcie_unregister(void)
{
	pci_unregister_driver(&mango_mgmt_pcie_driver);
}

int mango_mgmt_smi_pcie_register(void)
{
	return pci_register_driver(&mango_smi_pcie_driver);
}

void mango_mgmt_smi_pcie_unregister(void)
{
	pci_unregister_driver(&mango_smi_pcie_driver);
}
