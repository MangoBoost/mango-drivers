// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2023, MangoBoost, Inc. All rights reserved.
 */

#include "mango.h"
#include "dma.h"
#include "dma/qdma.h"
#include "dev.h"
#include "mango_res.h"
#include "shell/profile.h"

#include <linux/slab.h>
#include <linux/eventfd.h>

#include <libqdma/libqdma_export.h>
#include <xdev.h>

#define MAX_LOG (256)
#define QDMA_NUM_THREADS (1)
#define QDMA_INVALID_HNDL ((unsigned long)-1)

#define TO_DMA_PRIV(dma) (struct qdma_ops_priv *)(dma->ops_data)

#define MAX_QDMA_QUEUES (64)

struct qdma_ops_priv {
	struct mango_core_dev *core;
	struct mango_core_dma *dma;

	struct qdma_dev_conf conf;
	struct pci_dev *pdev;
	struct device *dev;

	int q_count;

	unsigned long handle;
	unsigned long h2c_handles[MAX_QDMA_QUEUES];
	unsigned long c2h_handles[MAX_QDMA_QUEUES];
};

static irqreturn_t qdma_device_intr_handler(int index, int irq, void *dev_id)
{
	struct xlnx_dma_dev *xdev = (struct xlnx_dma_dev *)dev_id;
	struct qdma_ops_priv *priv = (struct qdma_ops_priv *)xdev->conf.uld;

	return mango_core_intr_handler(index, priv->core);
}

static int qdma_device_check(struct qdma_ops_priv *priv)
{
	struct pci_dev *pdev = priv->pdev;
	struct xlnx_dma_dev *xdev;
	int i;

	xdev = xdev_find_by_pdev(pdev);
	if (!xdev) {
		dev_err(&pdev->dev, "Failed to find the QDMA instance");
		return -EINVAL;
	}

	for (i = 0; i < priv->conf.user_msix_qvec_max; i++)
		xdev->dev_intr_info_list[i].intr_vec_map.intr_handler =
			qdma_device_intr_handler;

	for (i = xdev->dvec_start_idx; i < xdev->num_vecs; i++)
		xdev->dev_intr_info_list[i].intr_vec_map.intr_handler =
			qdma_device_intr_handler;

	return 0;
}

static int qdma_device_config(struct qdma_ops_priv *priv)
{
	const struct mango_core_dma_conf *c =
		mango_core_shell_profile(priv->core)->dma_conf;
	const struct mango_core_qdma_conf *q =
		c && c->ops == &mango_core_qdma_ops
			? container_of(c, struct mango_core_qdma_conf, conf)
			: NULL;
	struct qdma_dev_conf *conf = &priv->conf;
	struct pci_dev *pdev = priv->pdev;

	conf->pdev = pdev;
	conf->qdma_drv_mode = AUTO_MODE;
	conf->intr_rngsz = QDMA_INTR_COAL_RING_SIZE;
	conf->master_pf = true;

	if (!q)
		return -ENODEV;
	conf->qsets_max = q->qsets_max;
	conf->qsets_base = q->qsets_base;
	conf->msix_qvec_max = q->msix_qvec_max;
	conf->mbox_msix_qvec_max = q->mbox_msix_qvec_max;
	conf->error_msix_qvec_max = q->error_msix_qvec_max;
	conf->user_msix_qvec_max = q->user_msix_qvec_max;
	conf->data_msix_qvec_max = q->data_msix_qvec_max;
	conf->skip_msix_setup = q->skip_msix_setup;
	conf->rdma_intr = q->rdma_intr;

	conf->mb_shell = true;

	conf->uld = (unsigned long)priv;

	return 0;
}

static int qdma_ops_init(void)
{
	if (libqdma_init(QDMA_NUM_THREADS, NULL))
		return -EINVAL;

	return 0;
}

static void qdma_ops_fini(void)
{
	libqdma_exit();
}

static bool qdma_ops_supported(struct mango_core_dma *dma)
{
	return qdma_check_valid_bar(
		mango_core_bar_data(dma->core, QDMA_CONFIG_BAR));
}

static int qdma_set_dma_mask(struct pci_dev *pdev)
{
	int err = dma_set_mask_and_coherent(&pdev->dev,
					    DMA_BIT_MASK(MANGO_DMA_ADDR_BITS));

	if (err)
		dev_err(&pdev->dev, "Failed to set DMA mask: %d", err);

	return err;
}

static int qdma_ops_alloc(struct mango_core_dma *dma)
{
	struct mango_core_dev *core = dma->core;
	struct qdma_ops_priv *priv;
	struct pci_dev *pdev = container_of(core->dev, struct pci_dev, dev);
	int i, err;

	priv = kzalloc(sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	priv->core = core;
	priv->dma = dma;
	priv->dev = core->dev;
	priv->pdev = pdev;

	for (i = 0; i < MAX_QDMA_QUEUES; i++) {
		priv->h2c_handles[i] = QDMA_INVALID_HNDL;
		priv->c2h_handles[i] = QDMA_INVALID_HNDL;
	}

	err = qdma_device_config(priv);
	if (err)
		goto free_dma;

	err = qdma_set_dma_mask(pdev);
	if (err)
		goto free_dma;

	err = qdma_device_open(MANGO_CORE_NAME, &priv->conf, &priv->handle);
	if (err)
		goto free_dma;

	err = qdma_device_check(priv);
	if (err)
		goto close_dma;

	dma->ops_data = priv;

	return 0;

close_dma:
	qdma_device_close(priv->pdev, priv->handle);
free_dma:
	kfree(priv);
	return err;
}

static void qdma_retained_finalize_cb(void *p)
{
	qdma_device_finalize_retained((unsigned long)p);
}

static void qdma_ops_free(struct mango_core_dma *dma)
{
	struct qdma_ops_priv *priv = TO_DMA_PRIV(dma);
	bool fenced;

	fenced = mango_core_failed(priv->core) &&
		 !mango_core_fence_dma(priv->core);

	if (qdma_device_has_retained(priv->handle)) {
		qdma_device_close_retain(priv->pdev, priv->handle);
		if (fenced) {
			qdma_retained_finalize_cb((void *)priv->handle);
			mango_res_quarantine_drain_core(priv->core);
		} else if (!mango_res_dma_quarantine_core_ptr(
				   priv->core, (void *)priv->handle,
				   qdma_retained_finalize_cb, "qdma-rings")) {
			pr_warn("mango_core: QDMA could not quarantine retained rings -- leaking them to avoid a DMA-after-free\n");
		}
	} else {
		qdma_device_close(priv->pdev, priv->handle);
	}

	kfree(priv);
}

static unsigned long qdma_ops_get_handle(struct mango_core_dma *dma)
{
	struct qdma_ops_priv *priv = TO_DMA_PRIV(dma);

	return priv->handle;
}

#if defined(CONFIG_PCI_IOV)
static int qdma_ops_config_sriov(struct mango_core_dma *dma, int num_vfs)
{
	struct qdma_ops_priv *priv = TO_DMA_PRIV(dma);
	struct pci_dev *pdev = priv->pdev;
	struct xlnx_dma_dev *xdev;

	xdev = xdev_find_by_pdev(pdev);
	if (!xdev) {
		dev_err(&pdev->dev, "Failed to find the QDMA instance");
		return -EINVAL;
	}

	if (num_vfs == 0) {
		xdev_sriov_disable(xdev);
		return 0;
	}

	return xdev_sriov_enable(xdev, num_vfs);
}
#endif

static int qdma_ops_dma_start(struct mango_core_dma *dma,
			      enum dma_data_direction dir, int qidx,
			      unsigned long flags)
{
	struct qdma_ops_priv *priv = TO_DMA_PRIV(dma);
	struct qdma_queue_conf q_conf;
	unsigned long d_hndl = priv->handle;
	unsigned long q_hndl;
	char log_msg[MAX_LOG];
	int err;

	memset(&q_conf, '\x00', sizeof(q_conf));

	q_conf.st = !!(flags & MANGO_DMA_ST_MODE);
	q_conf.qidx = qidx;
	switch (dir) {
	case MANGO_DMA_H2C:
		q_conf.q_type = Q_H2C;
		break;
	case MANGO_DMA_C2H:
		q_conf.q_type = Q_C2H;
		break;
	default:
		dev_err(priv->dev, "Unsupported direction: %d", dir);
		return -EINVAL;
	}

	if (flags & MANGO_DMA_PFETCH_ENABLE)
		q_conf.pfetch_en = 1;
	if (flags & MANGO_DMA_PFETCH_BYPASS)
		q_conf.pfetch_bypass = 1;
	if (flags & MANGO_DMA_DESC_BYPASS)
		q_conf.desc_bypass = 1;

	dev_dbg(priv->dev, "Enable DMA qid (%d) dir (%s) st (%d)", q_conf.qidx,
		q_conf.q_type ? "C2H" : "H2C", q_conf.st);

	err = qdma_queue_add(d_hndl, &q_conf, &q_hndl, log_msg, MAX_LOG);
	if (err < 0) {
		dev_err(priv->dev, "%s", log_msg);
		return err;
	}

	err = qdma_queue_start(d_hndl, q_hndl, log_msg, MAX_LOG);
	if (err < 0) {
		dev_err(priv->dev, "%s", log_msg);
		qdma_queue_remove(d_hndl, q_hndl, log_msg, MAX_LOG);
		return err;
	}

	if (dir == MANGO_DMA_H2C)
		priv->h2c_handles[qidx] = q_hndl;
	else
		priv->c2h_handles[qidx] = q_hndl;

	priv->q_count++;

	return 0;
}

static int qdma_queue_stop_auto(struct mango_core_dev *core,
				unsigned long qdma_hndl, unsigned long handle,
				char *buf, int buflen)
{
	if (mango_core_failed(core))
		return qdma_queue_stop_forced(qdma_hndl, handle, buf, buflen);
	return qdma_queue_stop(qdma_hndl, handle, buf, buflen);
}

static int qdma_ops_dma_stop(struct mango_core_dma *dma,
			     enum dma_data_direction dir, int qidx)
{
	struct qdma_ops_priv *priv = TO_DMA_PRIV(dma);
	unsigned long handle = QDMA_INVALID_HNDL;
	char log_msg[MAX_LOG];
	int err;

	if (qidx < 0 || qidx >= MAX_QDMA_QUEUES)
		return -ERANGE;

	if (dir == MANGO_DMA_H2C)
		handle = priv->h2c_handles[qidx];
	else if (dir == MANGO_DMA_C2H)
		handle = priv->c2h_handles[qidx];

	if (handle == QDMA_INVALID_HNDL)
		return -EINVAL;

	err = qdma_queue_stop_auto(priv->core, priv->handle, handle, log_msg,
				   MAX_LOG);
	if (err < 0) {
		dev_warn(priv->dev, "%s", log_msg);
		return err;
	}

	err = qdma_queue_remove(priv->handle, handle, log_msg, MAX_LOG);
	if (err < 0) {
		dev_warn(priv->dev, "%s", log_msg);
		return err;
	}

	if (priv->q_count <= 0) {
		dev_err(priv->dev, "Too many dma queue removal requests");
		return -ERANGE;
	}

	if (dir == MANGO_DMA_H2C)
		priv->h2c_handles[qidx] = QDMA_INVALID_HNDL;
	else
		priv->c2h_handles[qidx] = QDMA_INVALID_HNDL;

	priv->q_count--;

	return 0;
}
struct mango_core_dma_ops mango_core_qdma_ops = {
	.kind = MANGO_SHELL_DMA_QDMA,
	.pfetch_src = MANGO_SHELL_PFETCH_SRC_QDMA_BAR0,
	.pfetch_csr = &mango_core_qdma_pfetch_csr,
	.init = qdma_ops_init,
	.fini = qdma_ops_fini,
	.supported = qdma_ops_supported,
	.alloc = qdma_ops_alloc,
	.free = qdma_ops_free,
	.get_handle = qdma_ops_get_handle,
#if defined(CONFIG_PCI_IOV)
	.config_sriov = qdma_ops_config_sriov,
#endif
	.dma_start = qdma_ops_dma_start,
	.dma_stop = qdma_ops_dma_stop,
	.plan_entries = mango_core_qdma_plan_entries,
	.plan_qid = mango_core_qdma_plan_qid,
	.plan_qid_top = mango_core_qdma_plan_qid_top,
	.plan_flags = mango_core_qdma_plan_flags,
};
