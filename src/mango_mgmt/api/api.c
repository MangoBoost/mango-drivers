// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/delay.h>
#include <linux/err.h>
#include <linux/rcupdate.h>

#include "internal.h"
#include "api.h"
#include <linux/io.h>
#include <linux/pci.h>

#include "../regmap.h"
#include "../transport/transport.h"
#include "../transport/pcie.h"
#include "../mpipe/nat.h"
#include "../smi_glue.h"

DEFINE_XARRAY(mango_mgmt_device_xa);

struct mango_mgmt_project __rcu *mango_mgmt_projects[MANGO_MGMT_PRJ_MAX];
DEFINE_MUTEX(mango_mgmt_projects_lock);

static void mango_mgmt_rpc_on_ip_change(void *ctx, __be32 new_soc_ext)
{
	struct mango_mgmt_device_entry *entry = ctx;

	mango_mgmt_rpc_client_exit(&entry->fwd_rpc);

	if (new_soc_ext == MANGO_MGMT_IP_UNSET) {
		dev_info(entry->mgmt_dev->dev,
			 "RPC: IP removed, client shut down\n");
		return;
	}

	if (mango_mgmt_rpc_client_init(entry->mgmt_dev, &entry->fwd_rpc,
				       new_soc_ext, mango_mgmt_rpc_port))
		dev_err(entry->mgmt_dev->dev,
			"RPC: reconnect to new SoC IP failed\n");
	else
		dev_info(entry->mgmt_dev->dev,
			 "RPC: reconnected to new SoC IP %pI4\n", &new_soc_ext);
}

static int mango_mgmt_rpc_startup_kthread(void *data)
{
	struct mango_mgmt_device_entry *entry = data;
	struct mango_mgmt_dev *mgmt_dev = entry->mgmt_dev;
	bool is_soc = mango_mgmt_transport_is_soc_device(mgmt_dev);
	int ret;

	if (is_soc) {
		ret = mango_mgmt_rpc_server_init(mgmt_dev, &entry->fwd_rpc,
						 mango_mgmt_rpc_port,
						 &mango_mgmt_fwd_svc_version);
		if (ret)
			dev_err(mgmt_dev->dev,
				"RPC: forward server init failed (%d)\n", ret);
		else
			mango_mgmt_rpc_set_server_entry(entry);
	} else {
		struct mango_mgmt_mpipe_nat *nat =
			mango_mgmt_mpipe_get_nat(mgmt_dev);
		long ext;
		__be32 soc_ext;

		if (!nat)
			goto park;

		ret = wait_event_interruptible(
			nat->ready_wq,
			kthread_should_stop() || mango_mgmt_nat_ready(nat));
		if (kthread_should_stop() || ret)
			goto park;

		ext = atomic_long_read(&nat->external);
		soc_ext = nat_soc(ext);

		ret = mango_mgmt_rpc_client_init(mgmt_dev, &entry->fwd_rpc,
						 soc_ext, mango_mgmt_rpc_port);
		if (ret)
			dev_err(mgmt_dev->dev,
				"RPC: forward client init failed (%d)\n", ret);

		nat->on_ip_change = mango_mgmt_rpc_on_ip_change;
		nat->on_ip_change_ctx = entry;
	}

	dev_info(mgmt_dev->dev, "API RPC: started (%s mode)\n",
		 is_soc ? "SoC" : "Host");

park:
	for (;;) {
		set_current_state(TASK_INTERRUPTIBLE);
		if (kthread_should_stop())
			break;
		schedule();
	}
	__set_current_state(TASK_RUNNING);
	return 0;
}

int mango_mgmt_api_init(struct mango_mgmt_dev *mgmt_dev)
{
	struct mango_mgmt_device_entry *entry;
	int ret;

	if (!mgmt_dev || mgmt_dev->mgmt.devid < 0)
		return -EINVAL;

	entry = kzalloc(sizeof(*entry), GFP_KERNEL);
	if (!entry)
		return -ENOMEM;

	entry->mgmt_dev = mgmt_dev;
	entry->devid = mgmt_dev->mgmt.devid;

	entry->rpc_startup_thread =
		kthread_run(mango_mgmt_rpc_startup_kthread, entry,
			    "mango_mgmt_rpc/%d", mgmt_dev->mgmt.devid);
	if (IS_ERR(entry->rpc_startup_thread)) {
		ret = PTR_ERR(entry->rpc_startup_thread);
		dev_err(mgmt_dev->dev,
			"Failed to create RPC startup thread: %d", ret);
		kfree(entry);
		return ret;
	}

	ret = xa_insert(&mango_mgmt_device_xa, mgmt_dev->mgmt.devid, entry,
			GFP_KERNEL);
	if (ret) {
		if (ret == -EBUSY)
			ret = -EEXIST;
		kthread_stop(entry->rpc_startup_thread);
		kfree(entry);
		return ret;
	}

	ret = mango_mgmt_meta_attach_dev(entry);
	if (ret) {
		dev_warn(
			mgmt_dev->dev,
			"meta project attach failed (%d); introspection unavailable",
			ret);
	}

	dev_info(mgmt_dev->dev, "API initialized (devid=%d)",
		 mgmt_dev->mgmt.devid);
	return 0;
}

void mango_mgmt_api_exit(struct mango_mgmt_dev *mgmt_dev)
{
	struct mango_mgmt_device_entry *entry;

	if (!mgmt_dev)
		return;

	entry = xa_erase(&mango_mgmt_device_xa, mgmt_dev->mgmt.devid);
	if (entry) {
		struct mango_mgmt_mpipe_nat *nat =
			mango_mgmt_mpipe_get_nat(mgmt_dev);
		u32 prj_id, port;
		bool had_instances = false;

		mango_mgmt_meta_detach_dev(entry);

		if (nat) {
			nat->on_ip_change = NULL;
			nat->on_ip_change_ctx = NULL;
		}

		if (entry->rpc_startup_thread)
			kthread_stop(entry->rpc_startup_thread);

		mango_mgmt_rpc_set_server_entry(NULL);

		mango_mgmt_rpc_client_exit(&entry->fwd_rpc);
		mango_mgmt_rpc_server_exit(&entry->fwd_rpc);

		mutex_lock(&mango_mgmt_projects_lock);
		for (prj_id = 0; prj_id < MANGO_MGMT_PRJ_MAX; prj_id++) {
			if (rcu_dereference_protected(
				    entry->inst_devid[prj_id],
				    lockdep_is_held(
					    &mango_mgmt_projects_lock))) {
				WARN(1,
				     "mango_mgmt: devid %d prj %u still attached at api_exit\n",
				     mgmt_dev->mgmt.devid, prj_id);
				rcu_assign_pointer(entry->inst_devid[prj_id],
						   NULL);
				had_instances = true;
			}
			for (port = 0; port < MANGO_MGMT_MAX_PORTS; port++) {
				if (rcu_dereference_protected(
					    entry->inst_port[prj_id][port],
					    lockdep_is_held(
						    &mango_mgmt_projects_lock))) {
					WARN(1,
					     "mango_mgmt: devid %d prj %u port %u still attached at api_exit\n",
					     mgmt_dev->mgmt.devid, prj_id,
					     port);
					rcu_assign_pointer(
						entry->inst_port[prj_id][port],
						NULL);
					had_instances = true;
				}
			}
		}
		mutex_unlock(&mango_mgmt_projects_lock);
		if (had_instances)
			synchronize_rcu();

		kfree(entry);
	}

	dev_info(mgmt_dev->dev, "API uninitialized (devid=%d)",
		 mgmt_dev->mgmt.devid);
}

int mango_mgmt_api_module_init(void)
{
	return mango_mgmt_meta_module_init();
}

void mango_mgmt_api_module_exit(void)
{
	mango_mgmt_meta_module_exit();
	xa_destroy(&mango_mgmt_device_xa);
}

int mango_mgmt_get_soc_ip(int devid, __be32 *ip_addr, __be32 *netmask)
{
	struct mango_mgmt_device_entry *entry;
	struct mango_mgmt_mpipe_nat *nat;
	long ext;

	entry = xa_load(&mango_mgmt_device_xa, devid);
	if (!entry || !entry->mgmt_dev)
		return -ENODEV;

	nat = mango_mgmt_mpipe_get_nat(entry->mgmt_dev);
	if (!nat)
		return -ENODEV;

	ext = atomic_long_read(&nat->external);
	if (ext == MANGO_MGMT_IP_PAIR_UNSET)
		return -ENOLINK;

	*ip_addr = nat_soc(ext);
	{
		__be32 h = nat_host(ext);
		__be32 s = nat_soc(ext);
		u32 diff = ntohl(h) ^ ntohl(s);
		int prefixlen = diff ? (32 - fls(diff)) : 32;

		*netmask = htonl(~0u << (32 - prefixlen));
	}
	return 0;
}
EXPORT_SYMBOL_GPL(mango_mgmt_get_soc_ip);

static const enum mango_mgmt_block
	mango_mgmt_shell_blocks[MANGO_MGMT_SHELL_BLOCK_NUM] = {
		[MANGO_MGMT_SHELL_SYSMAN_AGN] = MGMT_BLK_V2_SYSMAN,
		[MANGO_MGMT_SHELL_SYSMAN_DED0] = MGMT_BLK_SYSMAN_DED0,
		[MANGO_MGMT_SHELL_SYSMAN_DED1] = MGMT_BLK_SYSMAN_DED1,
		[MANGO_MGMT_SHELL_PFCH_TAG0] = MGMT_BLK_PFCH_TAG0,
		[MANGO_MGMT_SHELL_PFCH_TAG1] = MGMT_BLK_PFCH_TAG1,
	};

static struct pci_dev *mango_mgmt_shell_function(const char *mgmt_addr)
{
	unsigned int domain, bus, dev, fn;

	if (!mgmt_addr ||
	    sscanf(mgmt_addr, MANGO_MGMT_PCIE_ADDR_PREFIX "%x:%x:%x.%x",
		   &domain, &bus, &dev, &fn) != 4)
		return NULL;
	return pci_get_domain_bus_and_slot(domain, bus, PCI_DEVFN(dev, fn));
}

static int mango_mgmt_shell_access(const char *mgmt_addr,
				   enum mango_mgmt_shell_block blk, u64 off,
				   u32 *val, bool write)
{
	struct mango_mgmt_dev *mgmt;
	struct pci_dev *pdev;
	void __iomem *base;
	u64 len;
	int err;

	if (blk < 0 || blk >= MANGO_MGMT_SHELL_BLOCK_NUM || (off & 3))
		return -EINVAL;
	pdev = mango_mgmt_shell_function(mgmt_addr);
	if (!pdev)
		return -ENODEV;
	if (pci_channel_offline(pdev)) {
		pci_dev_put(pdev);
		return -ENODEV;
	}
	device_lock(&pdev->dev);
	if (mango_mgmt_pcie_service_locked(pdev) != MANGO_MGMT_SVC_READY) {
		err = -ENODEV;
		goto unlock;
	}
	mgmt = pci_get_drvdata(pdev);
	err = mango_mgmt_regmap_block(mgmt, mango_mgmt_shell_blocks[blk], &base,
				      &len);
	if (!err && off > len - sizeof(u32))
		err = -ERANGE;
	if (!err) {
		if (write)
			writel(*val, base + off);
		else
			*val = readl(base + off);
	}
unlock:
	device_unlock(&pdev->dev);
	pci_dev_put(pdev);
	return err;
}

int mango_mgmt_shell_read32(const char *mgmt_addr,
			    enum mango_mgmt_shell_block blk, u64 off, u32 *val)
{
	return mango_mgmt_shell_access(mgmt_addr, blk, off, val, false);
}
EXPORT_SYMBOL_GPL(mango_mgmt_shell_read32);

int mango_mgmt_shell_write32(const char *mgmt_addr,
			     enum mango_mgmt_shell_block blk, u64 off, u32 val)
{
	return mango_mgmt_shell_access(mgmt_addr, blk, off, &val, true);
}
EXPORT_SYMBOL_GPL(mango_mgmt_shell_write32);

int mango_mgmt_get_device_count(void)
{
	struct mango_mgmt_device_entry *entry;
	unsigned long index;
	int count = 0;

	xa_for_each (&mango_mgmt_device_xa, index, entry)
		count++;

	return count;
}
EXPORT_SYMBOL_GPL(mango_mgmt_get_device_count);

bool mango_mgmt_device_is_ready(int devid)
{
	struct mango_mgmt_device_entry *entry;
	struct mango_mgmt_dev *mgmt_dev;

	entry = xa_load(&mango_mgmt_device_xa, devid);
	mgmt_dev = entry ? entry->mgmt_dev : NULL;
	if (!mgmt_dev) {
		pr_err("mango_mgmt: Device %d not found\n", devid);
		return false;
	}

	return atomic_read(&mgmt_dev->mgmt.ready) != 0;
}
EXPORT_SYMBOL_GPL(mango_mgmt_device_is_ready);

int mango_mgmt_get_devid(const char *mgmt_addr)
{
	struct mango_mgmt_device_entry *entry;
	unsigned long index;
	const char *dev_mgmt_addr;

	if (!mgmt_addr)
		return -EINVAL;

	xa_for_each (&mango_mgmt_device_xa, index, entry) {
		struct mango_mgmt_dev *mgmt_dev = entry->mgmt_dev;

		if (!mgmt_dev || !mgmt_dev->transport)
			continue;

		if (mango_mgmt_transport_is_soc_device(mgmt_dev))
			return entry->devid;

		dev_mgmt_addr = mgmt_dev->transport->get_mgmt_addr(mgmt_dev);
		if (dev_mgmt_addr && strcmp(dev_mgmt_addr, mgmt_addr) == 0)
			return entry->devid;
	}

	return -ENODEV;
}
EXPORT_SYMBOL_GPL(mango_mgmt_get_devid);

struct mango_mgmt_dev *mango_mgmt_dev_by_addr(const char *hw_addr)
{
	struct mango_mgmt_device_entry *entry;
	int devid;

	devid = mango_mgmt_get_devid(hw_addr);
	if (devid < 0)
		return NULL;

	entry = xa_load(&mango_mgmt_device_xa, devid);
	return entry ? entry->mgmt_dev : NULL;
}

static struct mango_mgmt_dev *mango_mgmt_eeprom_dev(int devid)
{
	struct mango_mgmt_device_entry *entry;

	entry = xa_load(&mango_mgmt_device_xa, devid);
	if (!entry || !entry->mgmt_dev)
		return ERR_PTR(-ENODEV);

	if (mango_mgmt_transport_is_soc_device(entry->mgmt_dev))
		return ERR_PTR(-EOPNOTSUPP);

	return entry->mgmt_dev;
}

int mango_mgmt_read_eeprom(int devid, u8 *buf, u16 len, u8 offset)
{
	struct mango_mgmt_dev *mgmt = mango_mgmt_eeprom_dev(devid);

	if (IS_ERR(mgmt))
		return PTR_ERR(mgmt);

	return mango_mgmt_smi_dev_eeprom_read(mgmt, buf, len, offset);
}
EXPORT_SYMBOL_GPL(mango_mgmt_read_eeprom);

int mango_mgmt_write_eeprom(int devid, u8 *buf, u16 len, u8 offset)
{
	struct mango_mgmt_dev *mgmt = mango_mgmt_eeprom_dev(devid);

	if (IS_ERR(mgmt))
		return PTR_ERR(mgmt);

	return mango_mgmt_smi_dev_eeprom_write(mgmt, buf, len, offset);
}
EXPORT_SYMBOL_GPL(mango_mgmt_write_eeprom);

int mango_mgmt_update_eeprom(int devid, u8 offset, u8 mask, u8 bits)
{
	struct mango_mgmt_dev *mgmt = mango_mgmt_eeprom_dev(devid);

	if (IS_ERR(mgmt))
		return PTR_ERR(mgmt);

	return mango_mgmt_smi_dev_eeprom_update(mgmt, offset, mask, bits);
}
EXPORT_SYMBOL_GPL(mango_mgmt_update_eeprom);

int __mango_mgmt_register_project(u32 prj_id,
				  const struct mango_mgmt_proc_desc *ops,
				  unsigned int n_ops, struct module *owner)
{
	struct mango_mgmt_project *p;
	int ret = 0;

	if (prj_id >= MANGO_MGMT_PRJ_MAX || !ops || !n_ops)
		return -EINVAL;

	p = kmalloc(sizeof(*p), GFP_KERNEL);
	if (!p)
		return -ENOMEM;
	p->ops = ops;
	p->n_ops = n_ops;
	p->owner = owner;

	mutex_lock(&mango_mgmt_projects_lock);
	if (rcu_dereference_protected(
		    mango_mgmt_projects[prj_id],
		    lockdep_is_held(&mango_mgmt_projects_lock))) {
		ret = -EEXIST;
		goto out;
	}
	rcu_assign_pointer(mango_mgmt_projects[prj_id], p);
	pr_info("mango_mgmt: project %u registered (%u ops)\n", prj_id, n_ops);
out:
	mutex_unlock(&mango_mgmt_projects_lock);
	if (ret)
		kfree(p);
	return ret;
}
EXPORT_SYMBOL_GPL(__mango_mgmt_register_project);

void mango_mgmt_unregister_project(u32 prj_id)
{
	struct mango_mgmt_project *p;
	struct mango_mgmt_device_entry *entry;
	unsigned long index;

	if (prj_id >= MANGO_MGMT_PRJ_MAX)
		return;

	mutex_lock(&mango_mgmt_projects_lock);

	p = rcu_dereference_protected(
		mango_mgmt_projects[prj_id],
		lockdep_is_held(&mango_mgmt_projects_lock));
	if (!p) {
		mutex_unlock(&mango_mgmt_projects_lock);
		return;
	}

	xa_for_each (&mango_mgmt_device_xa, index, entry) {
		u32 port;

		if (rcu_dereference_protected(
			    entry->inst_devid[prj_id],
			    lockdep_is_held(&mango_mgmt_projects_lock))) {
			WARN(1,
			     "mango_mgmt: prj %u devid %d still attached at unregister\n",
			     prj_id, entry->devid);
			rcu_assign_pointer(entry->inst_devid[prj_id], NULL);
		}
		for (port = 0; port < MANGO_MGMT_MAX_PORTS; port++) {
			if (rcu_dereference_protected(
				    entry->inst_port[prj_id][port],
				    lockdep_is_held(
					    &mango_mgmt_projects_lock))) {
				WARN(1,
				     "mango_mgmt: prj %u devid %d port %u still attached at unregister\n",
				     prj_id, entry->devid, port);
				rcu_assign_pointer(
					entry->inst_port[prj_id][port], NULL);
			}
		}
	}

	rcu_assign_pointer(mango_mgmt_projects[prj_id], NULL);
	mutex_unlock(&mango_mgmt_projects_lock);

	synchronize_rcu();
	kfree(p);
	pr_info("mango_mgmt: project %u unregistered\n", prj_id);
}
EXPORT_SYMBOL_GPL(mango_mgmt_unregister_project);

int mango_mgmt_attach_devid(u32 prj_id, int devid, void *priv)
{
	struct mango_mgmt_device_entry *entry;
	int ret = 0;

	if (prj_id >= MANGO_MGMT_PRJ_MAX || !priv)
		return -EINVAL;

	mutex_lock(&mango_mgmt_projects_lock);
	entry = xa_load(&mango_mgmt_device_xa, devid);
	if (!entry) {
		ret = -ENODEV;
		goto out;
	}
	if (rcu_dereference_protected(
		    entry->inst_devid[prj_id],
		    lockdep_is_held(&mango_mgmt_projects_lock))) {
		ret = -EEXIST;
		goto out;
	}
	rcu_assign_pointer(entry->inst_devid[prj_id], priv);
out:
	mutex_unlock(&mango_mgmt_projects_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(mango_mgmt_attach_devid);

void mango_mgmt_detach_devid(u32 prj_id, int devid)
{
	struct mango_mgmt_device_entry *entry;
	bool cleared = false;

	if (prj_id >= MANGO_MGMT_PRJ_MAX)
		return;

	mutex_lock(&mango_mgmt_projects_lock);
	entry = xa_load(&mango_mgmt_device_xa, devid);
	if (entry && rcu_dereference_protected(
			     entry->inst_devid[prj_id],
			     lockdep_is_held(&mango_mgmt_projects_lock))) {
		rcu_assign_pointer(entry->inst_devid[prj_id], NULL);
		cleared = true;
	}
	mutex_unlock(&mango_mgmt_projects_lock);

	if (cleared)
		synchronize_rcu();
}
EXPORT_SYMBOL_GPL(mango_mgmt_detach_devid);

int mango_mgmt_attach_port(u32 prj_id, int devid, u32 port, void *priv)
{
	struct mango_mgmt_device_entry *entry;
	int ret = 0;

	if (prj_id >= MANGO_MGMT_PRJ_MAX || port >= MANGO_MGMT_MAX_PORTS ||
	    !priv)
		return -EINVAL;

	mutex_lock(&mango_mgmt_projects_lock);
	entry = xa_load(&mango_mgmt_device_xa, devid);
	if (!entry) {
		ret = -ENODEV;
		goto out;
	}
	if (rcu_dereference_protected(
		    entry->inst_port[prj_id][port],
		    lockdep_is_held(&mango_mgmt_projects_lock))) {
		ret = -EEXIST;
		goto out;
	}
	rcu_assign_pointer(entry->inst_port[prj_id][port], priv);
out:
	mutex_unlock(&mango_mgmt_projects_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(mango_mgmt_attach_port);

void mango_mgmt_detach_port(u32 prj_id, int devid, u32 port)
{
	struct mango_mgmt_device_entry *entry;
	bool cleared = false;

	if (prj_id >= MANGO_MGMT_PRJ_MAX || port >= MANGO_MGMT_MAX_PORTS)
		return;

	mutex_lock(&mango_mgmt_projects_lock);
	entry = xa_load(&mango_mgmt_device_xa, devid);
	if (entry && rcu_dereference_protected(
			     entry->inst_port[prj_id][port],
			     lockdep_is_held(&mango_mgmt_projects_lock))) {
		rcu_assign_pointer(entry->inst_port[prj_id][port], NULL);
		cleared = true;
	}
	mutex_unlock(&mango_mgmt_projects_lock);

	if (cleared)
		synchronize_rcu();
}
EXPORT_SYMBOL_GPL(mango_mgmt_detach_port);
