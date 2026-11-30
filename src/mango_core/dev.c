// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2023, MangoBoost, Inc. All rights reserved.
 */

#include <linux/pci.h>
#include <linux/eventfd.h>
#include <mango_compat/eventfd.h>
#include <linux/uaccess.h>
#include <linux/delay.h>
#include <linux/ktime.h>
#include <linux/bitfield.h>
#include <linux/workqueue.h>
#include <linux/idr.h>

#include "mango.h"
#include "dev.h"
#include "dev_priv.h"
#include "aux.h"
#include "dma.h"
#include "cdev.h"
#include "devlink.h"
#include "debugfs.h"
#include "mango_res.h"
#include "monitor.h"
#include "regmap/common.h"
#include "shell/profile.h"
#include "smi/smi_api.h"

extern bool verbose;

static void mango_core_fail_work(struct work_struct *w);
static void mango_core_reset_work(struct work_struct *w);
static int mango_core_thermal_event(struct notifier_block *nb,
				    unsigned long action, void *data);

irqreturn_t mango_core_intr_handler(int index, void *data)
{
	struct mango_core_dev *core = data;
	struct mango_core_priv *priv = TO_CORE_PRIV(core);
	struct irq_handler_list *list;
	struct irq_handler_entry *entry;

	BUG_ON(!priv);

	if (mango_core_failed(core))
		return IRQ_HANDLED;

	if (index >= core->num_irq) {
		dev_warn(core->dev, "Invalid IRQ arrived: %d", index);
		return IRQ_HANDLED;
	}

	list = &priv->intr_handlers[index];
	spin_lock(&list->lock);
	list_for_each_entry (entry, &list->handlers, list) {
		entry->handler(index, entry->data);
	}
	if (list->efd_ctx)
		mango_compat_eventfd_signal(list->efd_ctx);
	spin_unlock(&list->lock);

	return IRQ_HANDLED;
}

static void mango_core_aux_init(struct mango_core_priv *priv)
{
	struct mango_aux_dev *aux;
	struct mango_core_dev *core = &priv->core;
	int i;

	if (shell_unrecognized(&priv->shell_regmap)) {
		dev_warn(core->dev,
			 "shell unrecognized: no auxiliary devices created");
		return;
	}

	mutex_lock(&priv->aux_lock);
	for (i = 0; i < MANGO_AUX_MAX; i++) {
		unsigned long flags;

		aux = mango_aux_dev_alloc(core, i, MANGO_AUX_IDX_SELF);
		if (!aux)
			continue;

		spin_lock_irqsave(&priv->aux_slot_lock, flags);
		priv->aux[i] = aux;
		spin_unlock_irqrestore(&priv->aux_slot_lock, flags);
	}
	mutex_unlock(&priv->aux_lock);
}

static void mango_core_aux_uninit(struct mango_core_priv *priv)
{
	struct mango_aux_dev *doomed[MANGO_AUX_MAX];
	unsigned long flags;
	int i;

	mutex_lock(&priv->aux_lock);

	spin_lock_irqsave(&priv->aux_slot_lock, flags);
	for (i = 0; i < MANGO_AUX_MAX; i++) {
		doomed[i] = priv->aux[i];
		priv->aux[i] = NULL;
	}
	spin_unlock_irqrestore(&priv->aux_slot_lock, flags);

	for (i = 0; i < MANGO_AUX_MAX; i++)
		if (doomed[i])
			mango_aux_dev_free(doomed[i]);

	mutex_unlock(&priv->aux_lock);
}

struct mango_aux_dev *mango_core_aux_get(struct mango_core_dev *core,
					 enum mango_aux_type type)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);

	if (type < 0 || type >= MANGO_AUX_MAX)
		return NULL;

	return priv->aux[type];
}
EXPORT_SYMBOL(mango_core_aux_get);

struct mango_aux_dev *mango_core_aux_get_ref(struct mango_core_dev *core,
					     enum mango_aux_type type)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);
	struct mango_aux_dev *aux;
	unsigned long flags;

	if (type < 0 || type >= MANGO_AUX_MAX)
		return NULL;

	spin_lock_irqsave(&priv->aux_slot_lock, flags);
	aux = priv->aux[type];
	if (aux)
		get_device(&aux->adev.dev);
	spin_unlock_irqrestore(&priv->aux_slot_lock, flags);

	return aux;
}

void mango_core_aux_put_ref(struct mango_aux_dev *aux)
{
	if (aux)
		put_device(&aux->adev.dev);
}

static void mango_core_cdev_init(struct mango_core_priv *priv)
{
	priv->cdev = mango_cdev_alloc(&priv->core);
	priv->debugfs = mango_core_debugfs_add(&priv->core);
}

static void mango_core_cdev_uninit(struct mango_core_priv *priv)
{
	mango_core_debugfs_remove(priv->debugfs);
	priv->debugfs = NULL;
	mango_cdev_free(priv->cdev);
	priv->cdev = NULL;
}

static void mango_core_open_monitor(struct mango_core_priv *priv)
{
	struct mango_core_dev *core = &priv->core;
	const char *card_info = NULL;
	int err;

	if (mango_core_monitor_init(core) < 0)
		return;

	priv->thermal_nb.notifier_call = mango_core_thermal_event;
	err = mango_core_monitor_register_alarm_notifier(core,
							 &priv->thermal_nb);
	if (err)
		dev_warn(core->dev, "over-temperature alarm unavailable (%d)\n",
			 err);
	else
		priv->thermal_nb_registered = true;

	if (mango_core_get_hw_port(core))
		return;

	dev_info(priv->core.dev, "HW Monitor open");

	card_info = mango_core_monitor_get_card_info(&priv->core,
						     MANGO_MONITOR_INFO_SERIAL);
	if (card_info)
		dev_info(priv->core.dev, "- Serial number: %s", card_info);
	else
		dev_dbg(priv->core.dev, "- Serial number: N/A");

	card_info = mango_core_monitor_get_card_info(
		&priv->core, MANGO_MONITOR_INFO_MACADDR);
	if (card_info)
		dev_info(priv->core.dev, "- MAC address: %pM", card_info);
	else
		dev_dbg(priv->core.dev, "- MAC address: N/A");
}

static void mango_core_close_monitor(struct mango_core_priv *priv)
{
	struct mango_core_dev *core = &priv->core;

	if (!core->monitor) {
		return;
	}

	if (priv->thermal_nb_registered) {
		mango_core_monitor_unregister_alarm_notifier(core,
							     &priv->thermal_nb);
		priv->thermal_nb_registered = false;
	}

	mango_core_monitor_cleanup(core);
}

bool mango_core_monitor_is_open(struct mango_core_dev *core)
{
	return core->monitor != NULL;
}

static int mango_core_quiesce_slot(struct mango_core_priv *priv, int i)
{
	struct mango_core_dev *core = &priv->core;
	const struct mango_shell_slot_reset *r = priv->shell.reset[i];
	int err;

	if (!r || !r->reset_at_probe || !mango_core_slot(core, i))
		return 0;
	err = mango_core_slot_reset_own(core, i);
	if (err)
		dev_err(core->dev,
			"datapath reset of aux type %d failed (%d)\n", i, err);
	return err;
}

static int mango_core_quiesce_datapath(struct mango_core_priv *priv)
{
	int i, err = 0;

	for (i = 0; !err && i < MANGO_AUX_MAX; i++)
		err = mango_core_quiesce_slot(priv, i);
	return err;
}

static void mango_core_latch_fini(struct mango_core_priv *priv)
{
	cancel_work_sync(&priv->fail_work);

	if (atomic_read(&priv->fail_claimed))
		mango_core_caution_release(priv->caution_cookie);
}

struct mango_core_dev *
mango_core_dev_alloc(struct device *dev, struct mango_core_transport *transport)
{
	struct mango_core_priv *priv;
	struct mango_core_dev *core;

	priv = kzalloc(sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return NULL;

	core = &priv->core;
	core->dev = dev;
	core->transport = transport;
	core->type = transport->type;

	priv->caution_cookie = -1;
	spin_lock_init(&priv->fence_lock);

	return core;
}

int mango_core_dev_init(struct mango_core_dev *core)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);
	bool shell_ok;
	struct mango_core_dma *dma;
	int err, i;

	if (!core->transport)
		return -EINVAL;

	core->verbose = verbose;

	INIT_WORK(&priv->fail_work, mango_core_fail_work);
	INIT_WORK(&priv->reset_work, mango_core_reset_work);
	mutex_init(&priv->aux_lock);
	mutex_init(&priv->shell_reset_lock);
	spin_lock_init(&priv->aux_slot_lock);
	for (i = 0; i < MAX_IRQ_VECS; i++) {
		INIT_LIST_HEAD(&priv->intr_handlers[i].handlers);
		spin_lock_init(&priv->intr_handlers[i].lock);
		priv->intr_handlers[i].efd = -1;
	}

	err = core->transport->map_registers(core);
	if (err < 0)
		goto fini_latch;

	shell_regmap_init(core, &priv->shell_regmap);
	shell_ok = shell_recognized(&priv->shell_regmap);
	if (shell_ok) {
		core->shell_version = priv->shell_regmap.shell_version;
		priv->shell_config = shell_regmap_read(&priv->shell_regmap,
						       SHELL_REG_INFO_CONFIG);
		priv->shell_feature = shell_regmap_read(&priv->shell_regmap,
							SHELL_REG_INFO_FEATURE);
		if (priv->shell_feature == VALUE_UNDEFINED)
			priv->shell_feature = 0;

		dev_info(core->dev, "- VERSION: 0x%08x", core->shell_version);
		if (shell_regmap_has_reg(&priv->shell_regmap,
					 SHELL_REG_INFO_BASELOGIC))
			dev_info(core->dev, "- BASELOGIC_VERSION: 0x%08x",
				 shell_regmap_read(&priv->shell_regmap,
						   SHELL_REG_INFO_BASELOGIC));
		if (shell_regmap_has_reg(&priv->shell_regmap,
					 SHELL_REG_INFO_BUILD_TIMESTAMP))
			dev_info(core->dev, "- BUILD_TIMESTAMP: 0x%08x",
				 shell_regmap_read(
					 &priv->shell_regmap,
					 SHELL_REG_INFO_BUILD_TIMESTAMP));
		dev_info(core->dev, "- CONFIGURATION: 0x%x",
			 priv->shell_config);
		dev_info(core->dev, "- FEATURE_MAP: 0x%x", priv->shell_feature);
	}

	if (core->transport->associate) {
		err = core->transport->associate(core);
		if (err < 0)
			goto unmap_registers;
	}

	mango_shell_profile_resolve(core, &priv->shell_regmap, &priv->shell);
	mango_core_cdev_init(priv);

	if (shell_ok) {
		err = mango_core_quiesce_datapath(priv);
		if (err)
			goto fini_cdev;
		dev_info(core->dev,
			 "datapath reset before enabling bus master\n");
	}

	dma = mango_core_dma_alloc(core);
	if (!dma) {
		dev_err(core->dev, "Failed to initialize a DMA device");
		err = -ENODEV;
		goto fini_cdev;
	}

	smp_store_release(&priv->dma, dma);

	mango_shell_profile_set_dma(dma, &priv->shell);

	err = core->transport->init_irq(core);
	if (err < 0)
		goto free_dma;

	mango_core_open_monitor(priv);
	priv->devlink = mango_core_devlink_create(core);
	mango_core_aux_init(priv);

	priv->initialized = true;

	return 0;

free_dma:
	mango_core_cdev_uninit(priv);
	mango_core_dma_free(priv->dma);
	priv->dma = NULL;
fini_cdev:
	mango_core_cdev_uninit(priv);
unmap_registers:
	core->transport->unmap_registers(core);
fini_latch:
	mango_core_latch_fini(priv);

	return err;
}

void mango_core_dev_free(struct mango_core_dev *core)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);

	if (priv->initialized) {
		cancel_work_sync(&priv->reset_work);
		mango_core_aux_uninit(priv);
		mango_core_devlink_destroy(priv->devlink);
		priv->devlink = NULL;

		mango_core_cdev_uninit(priv);

		mango_core_close_monitor(priv);

		core->transport->fini_irq(core);

		if (mango_core_failed(core))
			mango_core_fence_dma(core);

		mango_core_dma_free(priv->dma);
		priv->dma = NULL;

		if (mango_core_failed(core) &&
		    mango_res_quarantine_core_pending(core) &&
		    !mango_core_fence_dma(core))
			mango_res_quarantine_drain_core(core);

		core->transport->unmap_registers(core);

		mango_core_latch_fini(priv);
	}

	mango_res_retire_core(core);
	kfree(priv);
}

#if defined(CONFIG_PCI_IOV)
int mango_core_dev_sriov_enable(struct mango_core_dev *core, int num_vfs)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);
	struct mango_core_dma *dma = priv->dma;
	struct mango_aux_dev *net_aux;
	int err;

	err = dma->ops->config_sriov(dma, num_vfs);
	if (err < 0)
		return err;

	net_aux = priv->aux[MANGO_AUX_NET];
	if (net_aux && net_aux->dev && net_aux->cmd_handler) {
		err = net_aux->cmd_handler(net_aux, MANGO_AUX_CMD_SRIOV,
					   (void *)&num_vfs);
		if (err < 0) {
			dev_warn(
				core->dev,
				"Failed to enable SR-IOV with %d VFs (AUX NET)",
				num_vfs);
		}
	}

	return num_vfs;
}
#endif

struct devlink *mango_core_get_devlink(struct mango_core_dev *core)
{
	return TO_CORE_PRIV(core)->devlink;
}
EXPORT_SYMBOL(mango_core_get_devlink);

struct dentry *mango_core_debugfs_get_dev_root(struct mango_core_dev *core)
{
	return mango_core_debugfs_dir(TO_CORE_PRIV(core)->debugfs);
}
EXPORT_SYMBOL(mango_core_debugfs_get_dev_root);

struct dentry *mango_core_debugfs_get_res_root(struct mango_core_dev *core)
{
	return mango_core_debugfs_res_dir(TO_CORE_PRIV(core)->debugfs);
}

bool mango_core_use_pcie(struct mango_core_dev *core)
{
	return core != NULL;
}
EXPORT_SYMBOL(mango_core_use_pcie);

void mango_core_set_intr_handler(struct mango_core_dev *core, int index,
				 irq_handler_t intr_handler, void *intr_data)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);
	struct irq_handler_entry *entry;
	unsigned long flags;

	if (index >= core->num_irq) {
		dev_warn(core->dev, "Invalid IRQ index: %d", index);
		return;
	}

	entry = kmalloc(sizeof(*entry), GFP_KERNEL);
	if (!entry)
		return;

	entry->handler = intr_handler;
	entry->data = intr_data;

	spin_lock_irqsave(&priv->intr_handlers[index].lock, flags);
	list_add_tail(&entry->list, &priv->intr_handlers[index].handlers);
	spin_unlock_irqrestore(&priv->intr_handlers[index].lock, flags);
}
EXPORT_SYMBOL(mango_core_set_intr_handler);

void mango_core_unregister_intr_handler(struct mango_core_dev *core, int index,
					irq_handler_t intr_handler,
					void *intr_data)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);
	struct irq_handler_entry *entry, *tmp;
	unsigned long flags;

	if (index >= core->num_irq) {
		dev_warn(core->dev, "Invalid IRQ index: %d", index);
		return;
	}

	spin_lock_irqsave(&priv->intr_handlers[index].lock, flags);
	list_for_each_entry_safe (entry, tmp,
				  &priv->intr_handlers[index].handlers, list) {
		if (entry->data == intr_data) {
			list_del(&entry->list);
			kfree(entry);
			break;
		}
	}
	spin_unlock_irqrestore(&priv->intr_handlers[index].lock, flags);
}
EXPORT_SYMBOL(mango_core_unregister_intr_handler);

int mango_core_enable_dma(struct mango_core_dev *core,
			  enum dma_data_direction dir, int qidx,
			  unsigned long flags)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);
	struct mango_core_dma *dma = smp_load_acquire(&priv->dma);

	if (!dma)
		return -ENODEV;

	return dma->ops->dma_start(dma, dir, qidx, flags);
}
EXPORT_SYMBOL(mango_core_enable_dma);

void mango_core_disable_dma(struct mango_core_dev *core,
			    enum dma_data_direction dir, int qidx)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);
	struct mango_core_dma *dma = smp_load_acquire(&priv->dma);

	if (!dma)
		return;

	if (dma->ops->dma_stop(dma, dir, qidx) < 0)
		dev_warn(core->dev, "Failed to disable DMA: dir (%s) qid (%d)",
			 dir == MANGO_DMA_H2C ? "H2C" : "C2H", qidx);
}
EXPORT_SYMBOL(mango_core_disable_dma);

enum mango_device_type mango_core_get_device_type(struct mango_core_dev *core)
{
	if (!core)
		return MANGO_DEVICE_UNKNOWN;
	return mango_core_shell_profile(core)->product;
}
EXPORT_SYMBOL(mango_core_get_device_type);

const char *mango_core_get_mgmt_addr(struct mango_core_dev *core)
{
	if (!core || !core->transport || !core->transport->get_mgmt_addr)
		return NULL;
	return core->transport->get_mgmt_addr(core);
}
EXPORT_SYMBOL(mango_core_get_mgmt_addr);

int mango_core_dev_reset(struct mango_core_dev *core)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);
	struct mango_aux_dev *aux;
	int i;

	mutex_lock(&priv->aux_lock);

	for (i = 0; i < MANGO_AUX_MAX; i++) {
		aux = priv->aux[i];
		if (!aux)
			continue;

		device_lock(&aux->adev.dev);
		if (aux->dev && aux->cmd_handler)
			aux->cmd_handler(aux, MANGO_AUX_CMD_RESET, NULL);
		device_unlock(&aux->adev.dev);
	}

	mutex_unlock(&priv->aux_lock);

	return 0;
}

bool mango_core_resetting(struct mango_core_dev *core)
{
	return READ_ONCE(TO_CORE_PRIV(core)->resetting);
}
EXPORT_SYMBOL(mango_core_resetting);

void mango_core_dev_reset_prepare(struct mango_core_dev *core)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);
	int i;

	if (mango_core_failed(core))
		return;

	mutex_lock(&priv->aux_lock);
	if (!priv->resetting)
		priv->reset_detached = 0;
	WRITE_ONCE(priv->resetting, true);
	priv->reset_done_pending = true;

	for (i = 0; i < MANGO_AUX_MAX; i++) {
		struct mango_aux_dev *aux = priv->aux[i];

		if (!aux)
			continue;
		device_lock(&aux->adev.dev);
		if (aux->adev.dev.driver)
			__set_bit(i, &priv->reset_detached);
		device_unlock(&aux->adev.dev);
	}

	for (i = 0; i < MANGO_AUX_MAX; i++) {
		struct mango_aux_dev *aux = priv->aux[i];

		if (test_bit(i, &priv->reset_detached))
			device_release_driver(&aux->adev.dev);
	}
	mutex_unlock(&priv->aux_lock);

	if (priv->reset_detached)
		dev_info(core->dev,
			 "function reset: aux drivers released (%#lx)\n",
			 priv->reset_detached);
}

static void mango_core_reset_attach(struct mango_core_priv *priv, int type)
{
	struct mango_aux_dev *aux = priv->aux[type];
	int ret;

	if (!aux)
		return;
	ret = device_attach(&aux->adev.dev);
	if (ret <= 0)
		dev_warn(priv->core.dev,
			 "function reset: aux type %d did not re-attach (%d)\n",
			 type, ret);
}

static void mango_core_reset_finish(struct mango_core_priv *priv)
{
	struct mango_core_dev *core = &priv->core;
	unsigned long detached = priv->reset_detached;
	int i;

	priv->reset_detached = 0;

	if (mango_core_failed(core)) {
		WRITE_ONCE(priv->resetting, false);
		dev_warn(
			core->dev,
			"function reset: device failed; aux drivers stay released for re-enumeration\n");
		return;
	}

	if (mango_core_quiesce_datapath(priv)) {
		WRITE_ONCE(priv->resetting, false);
		dev_warn(
			core->dev,
			"function reset: datapath reset failed; aux drivers stay released (rebind them, or remove and rescan the function)\n");
		return;
	}
	WRITE_ONCE(priv->resetting, false);

	for (i = 0; i < MANGO_AUX_MAX; i++) {
		if (test_bit(i, &detached))
			mango_core_reset_attach(priv, i);
	}
	dev_info(core->dev,
		 "function reset: datapath reset, aux drivers re-attached\n");
}

static void mango_core_reset_work(struct work_struct *w)
{
	struct mango_core_priv *priv =
		container_of(w, struct mango_core_priv, reset_work);

	mutex_lock(&priv->aux_lock);
	if (priv->resetting && !priv->reset_done_pending)
		mango_core_reset_finish(priv);
	mutex_unlock(&priv->aux_lock);
}

void mango_core_dev_reset_done(struct mango_core_dev *core)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);

	if (mango_core_failed(core) && core->transport->fence_dma)
		core->transport->fence_dma(core);

	mutex_lock(&priv->aux_lock);
	priv->reset_done_pending = false;
	if (!priv->resetting)
		goto out;
	if (mango_core_dev_shell_needs_mgmt(core)) {
		queue_work(system_unbound_wq, &priv->reset_work);
		goto out;
	}
	mango_core_reset_finish(priv);
out:
	mutex_unlock(&priv->aux_lock);
}

static int mango_core_dev_map_irq(struct mango_core_dev *core,
				  struct file *owner, int efd, int vec)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);
	struct irq_handler_list *list;
	struct eventfd_ctx *ctx;
	unsigned long flags;

	if (vec < 0 || vec >= core->num_irq) {
		dev_warn(core->dev, "Invalid IRQ index: %d", vec);
		return -EINVAL;
	}

	list = &priv->intr_handlers[vec];
	ctx = eventfd_ctx_fdget(efd);
	if (IS_ERR(ctx)) {
		dev_err(core->dev, "Failed to find the associated eventfd ctx");
		return PTR_ERR(ctx);
	}

	spin_lock_irqsave(&list->lock, flags);
	if (list->efd_ctx) {
		spin_unlock_irqrestore(&list->lock, flags);
		eventfd_ctx_put(ctx);
		dev_err(core->dev, "Found already assigned event fd: %d", efd);
		return -EEXIST;
	}
	list->efd_ctx = ctx;
	list->efd = efd;
	list->efd_owner = owner;
	spin_unlock_irqrestore(&list->lock, flags);

	return 0;
}

static int mango_core_dev_unmap_irq(struct mango_core_dev *core,
				    struct file *owner, int efd, int vec)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);
	struct irq_handler_list *list;
	struct eventfd_ctx *ctx = NULL;
	unsigned long flags;

	if (vec < 0 || vec >= core->num_irq) {
		dev_warn(core->dev, "Invalid IRQ index: %d", vec);
		return -EINVAL;
	}

	list = &priv->intr_handlers[vec];
	spin_lock_irqsave(&list->lock, flags);
	if (list->efd == efd && list->efd_ctx && list->efd_owner == owner) {
		ctx = list->efd_ctx;
		list->efd = -1;
		list->efd_ctx = NULL;
		list->efd_owner = NULL;
	}
	spin_unlock_irqrestore(&list->lock, flags);

	if (ctx)
		eventfd_ctx_put(ctx);

	return 0;
}

void mango_core_dev_release_irqs(struct mango_core_dev *core,
				 struct file *owner)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);
	struct irq_handler_list *list;
	struct eventfd_ctx *ctx;
	unsigned long flags;
	int i;

	for (i = 0; i < core->num_irq; i++) {
		list = &priv->intr_handlers[i];
		ctx = NULL;
		spin_lock_irqsave(&list->lock, flags);
		if (list->efd_ctx && list->efd_owner == owner) {
			ctx = list->efd_ctx;
			list->efd = -1;
			list->efd_ctx = NULL;
			list->efd_owner = NULL;
		}
		spin_unlock_irqrestore(&list->lock, flags);
		if (ctx)
			eventfd_ctx_put(ctx);
	}
}

long mango_core_common_ioctl(struct mango_core_dev *core, struct file *f,
			     unsigned int cmd, unsigned long arg)
{
	struct mango_ioctl_common_irq irq;
	long err = 0L;

	switch (cmd) {
	case MANGO_IOCTL_COMMON_RESET:
		err = mango_core_dev_reset(core);
		break;
	case MANGO_IOCTL_COMMON_IRQ_MAP:
		if (copy_from_user(&irq,
				   (struct mango_ioctl_common_irq __user *)arg,
				   sizeof(irq)))
			return -EFAULT;

		err = mango_core_dev_map_irq(core, f, irq.efd, irq.vec);
		break;
	case MANGO_IOCTL_COMMON_IRQ_UNMAP:
		if (copy_from_user(&irq,
				   (struct mango_ioctl_common_irq __user *)arg,
				   sizeof(irq)))
			return -EFAULT;

		err = mango_core_dev_unmap_irq(core, f, irq.efd, irq.vec);
		break;
	default:
		return -ENOTTY;
	}

	return err;
}

static DEFINE_IDA(mango_caution);

int mango_core_caution_raise(const char *reason)
{
	int cookie;

	cookie = ida_alloc(&mango_caution, GFP_ATOMIC);
	if (cookie < 0)
		return cookie;

	pr_warn("mango_core: caution raised (#%d): %s\n", cookie, reason);

	return cookie;
}
EXPORT_SYMBOL(mango_core_caution_raise);

void mango_core_caution_release(int cookie)
{
	if (cookie < 0)
		return;

	ida_free(&mango_caution, cookie);
}
EXPORT_SYMBOL(mango_core_caution_release);

bool mango_core_caution(void)
{
	return !ida_is_empty(&mango_caution);
}
EXPORT_SYMBOL(mango_core_caution);

void mango_core_caution_registry_destroy(void)
{
	if (!ida_is_empty(&mango_caution))
		pr_warn("mango_core: caution(s) still outstanding at unload\n");
	ida_destroy(&mango_caution);
}

static void mango_core_broadcast_locked(struct mango_core_priv *priv,
					enum mango_aux_cmd cmd)
{
	int i;

	for (i = 0; i < MANGO_AUX_MAX; i++) {
		struct mango_aux_dev *aux = priv->aux[i];

		if (!aux)
			continue;

		device_lock(&aux->adev.dev);
		if (aux->dev && aux->cmd_handler)
			aux->cmd_handler(aux, cmd, NULL);
		device_unlock(&aux->adev.dev);
	}
}

static void mango_core_fail_work(struct work_struct *w)
{
	struct mango_core_priv *priv =
		container_of(w, struct mango_core_priv, fail_work);
	struct mango_core_dev *core = &priv->core;

	dev_warn(core->dev, "fatal: broadcasting quiesce to bound aux devices");

	mutex_lock(&priv->aux_lock);
	mango_core_broadcast_locked(priv, MANGO_AUX_CMD_FATAL);
	mutex_unlock(&priv->aux_lock);

	if (priv->failure.source == MANGO_FAIL_FROM_THERMAL)
		return;

	if (priv->failure.source != MANGO_FAIL_FROM_PCIE) {
		int err = mango_core_request_reset(core);

		if (err)
			dev_warn(
				core->dev,
				"automatic reset unavailable (%d); device left down; remove and rescan the function to recover\n",
				err);
	}
}

static void mango_core_latch_failure(struct mango_core_dev *core,
				     enum mango_fail_source source,
				     enum mango_aux_type src_aux, u64 code,
				     const char *summary)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);
	unsigned long flags;

	if (atomic_read(&priv->fail_claimed))
		goto wait_published;

	local_irq_save(flags);
	if (atomic_cmpxchg(&priv->fail_claimed, 0, smp_processor_id() + 1)) {
		local_irq_restore(flags);
		goto wait_published;
	}

	if (core->transport->fence_dma)
		core->transport->fence_dma(core);

	priv->failure.source = source;
	priv->failure.src_aux = src_aux;
	priv->failure.code = code;
	if (summary) {
		strscpy(priv->fail_summary, summary,
			sizeof(priv->fail_summary));
		priv->failure.summary = priv->fail_summary;
	}

	smp_store_release(&core->dead, true);
	local_irq_restore(flags);

	if (core->transport->fence_dma)
		dev_warn(core->dev, "fatal: bus mastering disabled\n");

	dev_err(core->dev, "HW FAILURE latched (source %d, code 0x%llx): %s",
		source, code, summary);

	priv->caution_cookie = mango_core_caution_raise(summary);

	queue_work(system_unbound_wq, &priv->fail_work);
	return;

wait_published:
	while (!smp_load_acquire(&core->dead)) {
		if (atomic_read(&priv->fail_claimed) ==
			    raw_smp_processor_id() + 1 ||
		    READ_ONCE(oops_in_progress))
			return;
		cpu_relax();
	}
}

static int mango_core_thermal_event(struct notifier_block *nb,
				    unsigned long action, void *data)
{
	struct mango_core_priv *priv =
		container_of(nb, struct mango_core_priv, thermal_nb);
	struct mango_core_dev *core = &priv->core;
	struct smi_alarm_event *evt = data;
	int err = -EOPNOTSUPP;

	if (action != SMI_ALARM_FPGA_OVER_TEMP &&
	    action != SMI_ALARM_ETH_OVER_TEMP)
		return NOTIFY_DONE;
	if (!evt || evt->action != SMI_ALARM_STATE_RAISED)
		return NOTIFY_DONE;
	if (evt->severity < SMI_ALARM_SEVERITY_FATAL)
		return NOTIFY_DONE;
	if (evt->addr.bus_type != SMI_BUS_TYPE_PCI)
		return NOTIFY_DONE;
	if (!mango_core_match_card(core, evt->addr.pci_dev))
		return NOTIFY_DONE;

	if (!mango_core_failed(core) || !priv->thermal_summary[0])
		snprintf(priv->thermal_summary, sizeof(priv->thermal_summary),
			 "%s over-temperature fatal (%ldC)",
			 action == SMI_ALARM_ETH_OVER_TEMP ? "ethernet"
							   : "FPGA",
			 evt->current_value);
	if (!mango_core_failed(core))
		mango_core_latch_failure(core, MANGO_FAIL_FROM_THERMAL,
					 MANGO_AUX_MAX, evt->current_value,
					 priv->thermal_summary);

	if (core->transport && core->transport->request_thermal_remove)
		err = core->transport->request_thermal_remove(
			core, priv->thermal_summary);
	if (err == -ENODEV || err == -EALREADY) {
		if (!priv->thermal_remove_retry_logged) {
			priv->thermal_remove_retry_logged = true;
			dev_warn(
				core->dev,
				"over-temperature: card removal not possible yet (%d); retrying on the next alarm\n",
				err);
		}
	} else if (err && !priv->thermal_remove_err_logged) {
		priv->thermal_remove_err_logged = true;
		dev_err(core->dev,
			"over-temperature: card removal failed or unavailable (%d); device left down\n",
			err);
	}

	return NOTIFY_OK;
}

void mango_core_latch_failure_pcie(struct mango_core_dev *core, u32 aer_status,
				   const char *summary)
{
	mango_core_latch_failure(core, MANGO_FAIL_FROM_PCIE, MANGO_AUX_MAX,
				 aer_status, summary);
}

int mango_core_get_failure(struct mango_core_dev *core,
			   struct mango_core_failure *out)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);

	if (!smp_load_acquire(&core->dead))
		return -EAGAIN;

	*out = priv->failure;
	return 0;
}
EXPORT_SYMBOL(mango_core_get_failure);

void mango_core_report_failure(struct mango_core_dev *core,
			       enum mango_aux_type src_aux, u64 code,
			       const char *reason)
{
	mango_core_latch_failure(core, MANGO_FAIL_FROM_AUX, src_aux, code,
				 reason);
}

EXPORT_SYMBOL(mango_core_report_failure);

int mango_core_request_reset(struct mango_core_dev *core)
{
	if (!core || !core->transport || !core->transport->request_reset)
		return -EOPNOTSUPP;

	return core->transport->request_reset(core);
}
EXPORT_SYMBOL(mango_core_request_reset);

int mango_core_fence_dma(struct mango_core_dev *core)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);
	bool first_failure = false;
	unsigned long flags;
	int rc;

	if (!mango_core_failed(core)) {
		dev_dbg(core->dev, "DMA fence refused: device not failed\n");
		return -EPERM;
	}

	if (smp_load_acquire(&core->dma_fenced))
		return 0;

	if (!core->transport->fence_dma_confirm) {
		dev_dbg(core->dev,
			"DMA fence not supported by this transport\n");
		return -EOPNOTSUPP;
	}

	spin_lock_irqsave(&priv->fence_lock, flags);

	if (core->dma_fenced) {
		spin_unlock_irqrestore(&priv->fence_lock, flags);
		return 0;
	}

	rc = core->transport->fence_dma_confirm(core);

	if (rc == 0 || rc == -ENODEV)
		smp_store_release(&core->dma_fenced, true);
	else if (!priv->fence_warned)
		priv->fence_warned = first_failure = true;

	spin_unlock_irqrestore(&priv->fence_lock, flags);

	switch (rc) {
	case 0:
		dev_info(core->dev, "DMA fence: bus mastering disabled\n");
		return 0;
	case -ENODEV:
		dev_info(core->dev, "DMA fence: device not present\n");
		return 0;
	default:
		dev_printk(first_failure ? KERN_WARNING : KERN_DEBUG, core->dev,
			   "DMA fence failed (%d)\n", rc);
		return rc;
	}
}
EXPORT_SYMBOL(mango_core_fence_dma);

const struct mango_shell_profile *
mango_core_shell_profile(struct mango_core_dev *core)
{
	return &TO_CORE_PRIV(core)->shell;
}

bool mango_core_dev_shell_needs_mgmt(struct mango_core_dev *core)
{
	return shell_recognized(&TO_CORE_PRIV(core)->shell_regmap);
}

int mango_core_dev_shell_regmap_format_name(struct mango_core_dev *core,
					    char *buf, size_t len)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);

	return shell_regmap_format_name(&priv->shell_regmap, buf, len);
}

u32 mango_core_dev_shell_version(struct mango_core_dev *core)
{
	struct mango_core_priv *priv = TO_CORE_PRIV(core);

	return priv->shell_regmap.shell_version;
}

static bool mango_core_card_info(struct mango_core_dev *core,
				 enum mango_monitor_info info, const void **out)
{
	char *value;

	if (!core->monitor)
		return false;

	value = mango_core_monitor_get_card_info(core, info);
	if (!value)
		return false;

	*out = value;
	return true;
}

bool mango_core_get_mac_addr(struct mango_core_dev *core, const u8 **mac)
{
	return mango_core_card_info(core, MANGO_MONITOR_INFO_MACADDR,
				    (const void **)mac);
}
EXPORT_SYMBOL(mango_core_get_mac_addr);

bool mango_core_get_serial_number(struct mango_core_dev *core,
				  const char **serial)
{
	return mango_core_card_info(core, MANGO_MONITOR_INFO_SERIAL,
				    (const void **)serial);
}
EXPORT_SYMBOL(mango_core_get_serial_number);

u32 mango_core_get_hw_port(struct mango_core_dev *core)
{
	if (!core->transport->get_hw_port)
		return 0;

	return core->transport->get_hw_port(core);
}
EXPORT_SYMBOL(mango_core_get_hw_port);

u32 mango_core_get_func_id(struct mango_core_dev *core)
{
	if (!core->transport->get_func_id)
		return 0;

	return core->transport->get_func_id(core);
}
EXPORT_SYMBOL(mango_core_get_func_id);

bool mango_core_match_card(struct mango_core_dev *core, struct pci_dev *dev)
{
	if (!core->transport->match_card)
		return false;

	return core->transport->match_card(core, dev);
}
EXPORT_SYMBOL(mango_core_match_card);

int mango_core_get_irq(struct mango_core_dev *core, int vec)
{
	if (!core->transport->get_irq)
		return -EINVAL;

	return core->transport->get_irq(core, vec);
}
EXPORT_SYMBOL(mango_core_get_irq);

void mango_core_dev_hw_id_write(struct mango_core_dev *core, u32 val)
{
	struct mango_core_priv *const priv = TO_CORE_PRIV(core);
	struct shell_regmap *const regmap = &priv->shell_regmap;

	u32 back;

	if (!shell_recognized(regmap))
		return;
	shell_regmap_write(regmap, SHELL_REG_HW_ID, val);

	back = shell_regmap_read(regmap, SHELL_REG_HW_ID);
	if (back != VALUE_UNDEFINED && back != val)
		dev_warn(
			core->dev,
			"HW_ID reads 0x%08x after writing 0x%08x: secondary ports cannot pair through it\n",
			back, val);
}

u32 mango_core_dev_hw_id_read(struct mango_core_dev *core)
{
	struct mango_core_priv *const priv = TO_CORE_PRIV(core);
	struct shell_regmap *const regmap = &priv->shell_regmap;

	return shell_regmap_read(regmap, SHELL_REG_HW_ID);
}

int mango_core_dev_shell_way_id_read(struct mango_core_dev *core, u32 *val)
{
	struct shell_regmap *const regmap = &TO_CORE_PRIV(core)->shell_regmap;

	if (!shell_regmap_has_reg(regmap, SHELL_REG_DED_WAY_ID))
		return -EOPNOTSUPP;
	return shell_regmap_read_status(regmap, SHELL_REG_DED_WAY_ID, val);
}

void mango_core_dev_shell_forget_mgmt_addr(struct mango_core_dev *core)
{
	TO_CORE_PRIV(core)->shell_regmap.mgmt_addr = NULL;
}

u64 mango_core_dev_shell_read64(struct mango_core_dev *core, enum shell_reg reg)
{
	struct mango_core_priv *const priv = TO_CORE_PRIV(core);

	return shell_regmap_read64(&priv->shell_regmap, reg);
}
