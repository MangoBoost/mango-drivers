// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2023 - 2025 Advanced Micro Devices, Inc. All rights reserved.
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/device.h>
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/list.h>
#include <linux/module.h>
#include <linux/pci.h>

#include "backend/smi_smc_control.h"
#include "contract/smi/smi_abi_v2_kernel.h"
#include "core/smi_alarm.h"
#include "core/smi_card_wire.h"
#include "core/smi_gate.h"
#include "core/smi_sensor.h"
#include "frontend/smi_frontend.h"
#include "frontend/smi_node.h"

#include "smi_host.h"
#include "smi_top.h"
#include "smi.h"

bool smi_debug_enabled = false;

static LIST_HEAD(smi_device_list);
static DEFINE_MUTEX(pf_dev_lock);

static const struct smi_host_ops *host_ops;

void smi_set_host(const struct smi_host_ops *ops)
{
	host_ops = ops;
}

const struct smi_host_ops *smi_host(void)
{
	return host_ops;
}

static void smc_event_cb(enum smc_event_id id, void *data)
{
	struct pf_dev_struct *pf_dev = data;

	switch (id) {
	case SMC_EVENT_ID_HEARTBEAT_EXPIRED:
		PR_ERR("SMC Heartbeat expired event received");
		break;

	case SMC_EVENT_ID_CARD_RESTARTED:
		PR_ERR("SMC session ended (card gone), stopping submissions...");
		if (!pf_dev) {
			PR_ERR("SMC callback cannot recover! dev/pf_dev invalid");
		} else {
			WRITE_ONCE(pf_dev->state, PF_DEV_STATE_NO_SMC);
			smi_device_quiesce(pf_dev);
		}
		break;

	case SMC_EVENT_ID_POLL:
		if (!smi_pf_dev_refusal(pf_dev))
			smi_alarm_evaluate(pf_dev);
		if (pf_dev && pf_dev->reattach) {
			mutex_lock(&pf_dev->reattach_lock);
			if (!pf_dev->reattach_requested &&
			    READ_ONCE(pf_dev->state) != PF_DEV_STATE_SHUTDOWN)
				pf_dev->reattach_requested =
					pf_dev->reattach(pf_dev->dev);
			mutex_unlock(&pf_dev->reattach_lock);
		}
		break;

	case SMC_EVENT_ID_HEARTBEAT_FATAL:
		PR_ERR("SMC Heartbeat fatal event received, stopping GCQ...");
		if (!pf_dev) {
			PR_ERR("SMC Heartbeat callback cannot recover! dev/pf_dev invalid");
		} else {
			WRITE_ONCE(pf_dev->state, PF_DEV_STATE_NO_SMC);
			smi_smc_disconnect(pf_dev->smc_ctx);
		}
		break;

	default:
		break;
	}
}

bool smi_pf_dev_v2(const struct pf_dev_struct *pf_dev)
{
	return pf_dev->facts.gens_bit == SMI_V2_GEN_BIT;
}

int smi_pf_dev_locate(struct pf_dev_struct *pf_dev, uint16_t seconds)
{
	if (!pf_dev)
		return -EINVAL;
	if (!smi_pf_dev_ready(pf_dev) || !pf_dev->smc_ctx)
		return -ENODEV;

	return smi_card_wire(pf_dev)->locate(pf_dev, seconds);
}

void smi_device_quiesce(struct pf_dev_struct *pf_dev)
{
	if (pf_dev && pf_dev->smc_ctx)
		smi_smc_quiesce(pf_dev->smc_ctx);
}

void smi_device_announce(struct pf_dev_struct *pf_dev)
{
	smi_node_announce(&pf_dev->cdev);
}

void smi_device_hold_reattach(struct pf_dev_struct *pf_dev)
{
	if (!pf_dev)
		return;
	mutex_lock(&pf_dev->reattach_lock);
	pf_dev->reattach_requested = true;
	mutex_unlock(&pf_dev->reattach_lock);
}

static void shutdown_pf_dev_services(struct pf_dev_struct *pf_dev)
{
	s64 quiesce_aborts;
	s64 shutdown_aborts;

	if (!pf_dev || (pf_dev->state == PF_DEV_STATE_SHUTDOWN))
		return;

	WRITE_ONCE(pf_dev->state, PF_DEV_STATE_SHUTDOWN);

	if (pf_dev->smc_ctx)
		smi_smc_teardown(pf_dev);

	shutdown_aborts =
		atomic64_read(&pf_dev->cmd_aborted[SMI_CMD_ABORT_SHUTDOWN]);
	quiesce_aborts =
		atomic64_read(&pf_dev->cmd_aborted[SMI_CMD_ABORT_QUIESCE]);
	if (quiesce_aborts || shutdown_aborts)
		SMI_DEV_INFO(
			pf_dev->dev,
			"SMC commands canceled during shutdown: pre-submit=%lld live=%lld",
			quiesce_aborts, shutdown_aborts);
}

static void delete_pf_dev_data(struct pf_dev_struct *pf_dev)
{
	if (!pf_dev)
		return;
	mutex_lock(&pf_dev_lock);
	list_del(&pf_dev->node);
	mutex_unlock(&pf_dev_lock);

	shutdown_pf_dev_services(pf_dev);

	smi_frontend_unpresent(pf_dev);

	delete_sensors(pf_dev);
}

static void release_pf_dev_entry(struct kref *ref)
{
	struct pf_dev_struct *pf_dev = NULL;

	if (!ref)
		return;

	pf_dev = container_of(ref, struct pf_dev_struct, refcount);

	up(&pf_dev->remove_sema);
}

static struct pf_dev_struct *smi_pf_dev_of_locked(struct device *dev)
{
	struct pf_dev_struct *pos;

	list_for_each_entry (pos, &smi_device_list, node)
		if (pos->dev == dev || smi_frontend_hwmon(pos) == dev)
			return pos;

	return NULL;
}

struct pf_dev_struct *smi_pf_dev_of(struct device *dev)
{
	struct pf_dev_struct *pf_dev;

	mutex_lock(&pf_dev_lock);
	pf_dev = smi_pf_dev_of_locked(dev);
	mutex_unlock(&pf_dev_lock);
	return pf_dev;
}

struct pf_dev_struct *smi_pf_dev_get(struct pf_dev_struct *pf_dev)
{
	if (!pf_dev || !smp_load_acquire(&pf_dev->enabled) ||
	    !kref_get_unless_zero(&pf_dev->refcount))
		return NULL;
	return pf_dev;
}

struct pf_dev_struct *get_pf_dev_entry(void *cache,
				       enum pf_dev_cache_type cache_type)
{
	struct pf_dev_struct *entry = NULL;

	if (!cache)
		return NULL;

	mutex_lock(&pf_dev_lock);

	switch (cache_type) {
	case PF_DEV_CACHE_DEV:
		entry = smi_pf_dev_of_locked((struct device *)cache);
		break;

	case PF_DEV_CACHE_INODE: {
		struct inode *inode = (struct inode *)cache;
		struct pf_dev_struct *pos;

		list_for_each_entry (pos, &smi_device_list, node) {
			if (pos->cdev.cdev && pos->cdev.cdev == inode->i_cdev) {
				entry = pos;
				break;
			}
		}
		break;
	}

	default:
		break;
	}

	entry = smi_pf_dev_get(entry);
	mutex_unlock(&pf_dev_lock);
	return entry;
}

static struct pf_dev_struct *smi_get_platform_pf_dev(void)
{
	struct pf_dev_struct *entry = NULL, *pos;

	mutex_lock(&pf_dev_lock);
	list_for_each_entry (pos, &smi_device_list, node) {
		if (!pos || !pos->dev || dev_is_pci(pos->dev))
			continue;
		entry = smi_pf_dev_get(pos);
		if (entry)
			break;
	}
	mutex_unlock(&pf_dev_lock);

	return entry;
}

static struct pf_dev_struct *
smi_pf_dev_of_pci(unsigned int dom, unsigned int bus, unsigned int devfn)
{
	struct pci_dev *pdev = pci_get_domain_bus_and_slot(dom, bus, devfn);
	struct pf_dev_struct *pf_dev =
		pdev ? get_pf_dev_entry(&pdev->dev, PF_DEV_CACHE_DEV) : NULL;

	pci_dev_put(pdev);
	return pf_dev;
}

int smi_addr_parse(const char *hw_addr, struct smi_addr *addr)
{
	if (!hw_addr)
		return -EINVAL;
	addr->mmio = !strncmp(hw_addr, "mmio:", 5);
	if (addr->mmio)
		return 0;
	if (strncmp(hw_addr, "pcie:", 5) ||
	    sscanf(hw_addr + 5, "%x:%x:%x.%x", &addr->dom, &addr->bus,
		   &addr->slot, &addr->func) != 4 ||
	    addr->bus > 0xff || addr->slot > 0x1f || addr->func > 7)
		return -EINVAL;
	return 0;
}

bool smi_addr_holds(const struct smi_addr *addr, struct device *dev)
{
	struct pci_dev *pdev;

	if (!dev_is_pci(dev))
		return addr->mmio;
	pdev = to_pci_dev(dev);
	return !addr->mmio && pci_domain_nr(pdev->bus) == addr->dom &&
	       pdev->bus->number == addr->bus &&
	       PCI_SLOT(pdev->devfn) == addr->slot;
}

struct pf_dev_struct *smi_pf_dev_of_addr(const char *hw_addr)
{
	struct pf_dev_struct *pf_dev;
	struct smi_addr addr;
	unsigned int fn;

	if (smi_addr_parse(hw_addr, &addr))
		return NULL;
	if (addr.mmio)
		return smi_get_platform_pf_dev();

	pf_dev = smi_pf_dev_of_pci(addr.dom, addr.bus,
				   PCI_DEVFN(addr.slot, addr.func));
	for (fn = 0; !pf_dev && fn < 8; fn++)
		if (fn != addr.func)
			pf_dev = smi_pf_dev_of_pci(addr.dom, addr.bus,
						   PCI_DEVFN(addr.slot, fn));

	return pf_dev;
}

void put_pf_dev_entry(struct pf_dev_struct *pf_dev)
{
	if (pf_dev)
		kref_put(&pf_dev->refcount, release_pf_dev_entry);
}

void smi_pf_dev_for_each(void (*fn)(struct pf_dev_struct *pf_dev, void *arg),
			 void *arg)
{
	struct pf_dev_struct *pf_dev;

	mutex_lock(&pf_dev_lock);
	list_for_each_entry (pf_dev, &smi_device_list, node)
		fn(pf_dev, arg);
	mutex_unlock(&pf_dev_lock);
}

static ssize_t smi_debug_enabled_store(struct device_driver *drv,
				       const char *buf, size_t count)
{
	int ret = 0;
	long val = 0;

	ret = kstrtol(buf, 10, &val);
	if (ret)
		return ret;

	smi_debug_enabled = (bool)val;

	return count;
}

static ssize_t smi_debug_enabled_show(struct device_driver *drv, char *buf)
{
	return sysfs_emit(buf, "%d\n", smi_debug_enabled);
}

static struct driver_attribute driver_attr_ami_debug_enabled = {
	.attr = { .name = "smi_debug_enabled", .mode = 0644 },
	.show = smi_debug_enabled_show,
	.store = smi_debug_enabled_store
};

static struct attribute *smi_driver_attrs[] = {
	&driver_attr_ami_debug_enabled.attr, NULL
};

const struct attribute_group smi_driver_group = {
	.attrs = smi_driver_attrs,
};

static struct pf_dev_struct *smi_alloc_pf_dev(struct device *dev)
{
	struct pf_dev_struct *pf_dev;

	pf_dev = devm_kzalloc(dev, sizeof(struct pf_dev_struct), GFP_KERNEL);
	if (!pf_dev)
		return ERR_PTR(-ENOMEM);

	pf_dev->state = PF_DEV_STATE_INIT;
	pf_dev->enabled = false;

	pf_dev->dev = dev;
	pf_dev->sensor_refresh = SENSOR_REFRESH_TIMEOUT_MS;

	snprintf(pf_dev->slot_name, sizeof(pf_dev->slot_name), "%s",
		 dev_name(dev));

	sema_init(&pf_dev->remove_sema, 0);
	smi_gate_init(&pf_dev->gate);
	mutex_init(&pf_dev->sensor_lock);
	mutex_init(&pf_dev->reattach_lock);
	mutex_init(&pf_dev->eeprom_lock);
	mutex_init(&pf_dev->flash_lock);
	kref_init(&pf_dev->refcount);

	mutex_lock(&pf_dev_lock);
	list_add_tail(&pf_dev->node, &smi_device_list);
	mutex_unlock(&pf_dev_lock);

	return pf_dev;
}

static int smi_init_smc_services(struct pf_dev_struct *pf_dev,
				 struct smi_init_data *init_data,
				 int *empty_sdr_count)
{
	int ret;

	ret = smi_smc_setup(pf_dev, init_data, smc_event_cb);
	if (ret) {
		pf_dev->smc_ctx = NULL;
		if (ret == -EPROBE_DEFER || ret == -ECANCELED)
			return ret;

		pf_dev->state = PF_DEV_STATE_NO_SMC;
		return SUCCESS;
	}

	smi_smc_facts(pf_dev->smc_ctx, &pf_dev->facts);

	if (wait_sensor_service_ready(pf_dev) == -ECANCELED)
		return -ECANCELED;
	ret = discover_sensors(pf_dev, empty_sdr_count);
	if (ret == -ECANCELED)
		return ret;
	if (!ret) {
		if (smi_alarm_init(pf_dev)) {
			SMI_DEV_ERR(pf_dev->dev, "no alarm monitors");
			pf_dev->state = PF_DEV_STATE_INIT_ERROR;
		}

		ret = smi_frontend_bind(pf_dev, smi_uapi_wanted(pf_dev));
		if (ret)
			pf_dev->state = PF_DEV_STATE_INIT_ERROR;
	} else {
		pf_dev->state = PF_DEV_STATE_INIT_ERROR;
	}

	smi_smc_discovery_done(pf_dev->smc_ctx);

	return SUCCESS;
}

#define SMI_PROTECT_WAIT_MS (300 * MSEC_PER_SEC)

void smi_device_close(struct pf_dev_struct *pf_dev)
{
	if (!pf_dev)
		return;

	mutex_lock(&pf_dev_lock);
	WRITE_ONCE(pf_dev->enabled, false);
	mutex_unlock(&pf_dev_lock);
	smi_gate_shut(pf_dev);
	smi_gate_end_contexts(pf_dev);

	if (!smi_gate_wait_protected(pf_dev, SMI_PROTECT_WAIT_MS))
		SMI_DEV_WARN(pf_dev->dev,
			     "a burn is still running: stopping it");

	smi_device_quiesce(pf_dev);

	smi_gate_drop_files(pf_dev);
	smi_gate_drain(pf_dev);
}

void smi_device_remove(struct pf_dev_struct *pf_dev)
{
	struct device *dev;
	void *group;

	if (!pf_dev)
		return;

	smi_device_close(pf_dev);

	dev = pf_dev->dev;
	group = pf_dev->devres_group;

	put_pf_dev_entry(pf_dev);

	smi_frontend_leave(pf_dev);

	down(&pf_dev->remove_sema);

	delete_pf_dev_data(pf_dev);
	devres_release_group(dev, group);
}

static struct pf_dev_struct *smi_session_open(struct device *dev,
					      struct smi_init_data *init_data)
{
	struct pf_dev_struct *pf_dev;
	void *group;

	if (smi_pf_dev_of(dev)) {
		SMI_DEV_ERR(dev, "an SMI session is already attached");
		return ERR_PTR(-EBUSY);
	}

	group = devres_open_group(dev, NULL, GFP_KERNEL);
	if (!group)
		return ERR_PTR(-ENOMEM);

	pf_dev = smi_alloc_pf_dev(dev);
	if (IS_ERR(pf_dev)) {
		devres_release_group(dev, group);
		return pf_dev;
	}
	pf_dev->devres_group = group;

	pf_dev->fence_ops = init_data->fence_ops;
	pf_dev->reattach = init_data->reattach;
	return pf_dev;
}

static struct pf_dev_struct *smi_session_finish(struct pf_dev_struct *pf_dev,
						int ret, int empty_sdr_count)
{
	struct device *dev = pf_dev->dev;
	void *group = pf_dev->devres_group;
	int found;

	if (ret)
		goto cleanup;

	found = smi_frontend_present(pf_dev, smi_uapi_wanted(pf_dev));
	if (found < 0) {
		ret = found;
		goto cleanup;
	}

	if (pf_dev->state == PF_DEV_STATE_INIT) {
		if (found == SMI_FACE_FOUND_BROKEN)
			pf_dev->state = PF_DEV_STATE_INIT_ERROR;
		else if (empty_sdr_count || (found == SMI_FACE_FOUND_MISSING))
			pf_dev->state = PF_DEV_STATE_MISSING_INFO;
		else
			pf_dev->state = PF_DEV_STATE_READY;
	}

	smi_smc_attached(pf_dev->smc_ctx);
	smp_store_release(&pf_dev->enabled, true);

	devres_close_group(dev, group);
	return pf_dev;

cleanup:
	shutdown_pf_dev_services(pf_dev);
	delete_sensors(pf_dev);
	pf_dev->frontend.hwmon = NULL;
	mutex_lock(&pf_dev_lock);
	pf_dev->enabled = false;
	list_del(&pf_dev->node);
	mutex_unlock(&pf_dev_lock);
	devres_release_group(dev, group);
	return ERR_PTR(ret);
}

struct pf_dev_struct *smi_device_init(struct device *dev,
				      struct smi_init_data *init_data)
{
	struct pf_dev_struct *pf_dev;
	int empty_sdr_count = 0;
	int ret;

	if (!dev || !init_data)
		return ERR_PTR(-EINVAL);

	pf_dev = smi_session_open(dev, init_data);
	if (IS_ERR(pf_dev))
		return pf_dev;

	ret = smi_init_smc_services(pf_dev, init_data, &empty_sdr_count);
	return smi_session_finish(pf_dev, ret, empty_sdr_count);
}
