// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/sysfs.h>
#include <linux/timekeeping.h>

#include <mango_compat/sysfs.h>

#include "ethport_internal.h"

static ssize_t ethport_file_show(struct device *dev,
				 struct device_attribute *da, char *buf)
{
	const struct mango_mgmt_ethport_file *file =
		container_of(da, struct mango_mgmt_ethport_file, da);
	u64 val;
	int ret = mango_mgmt_ethport_value(file->port, file->id, &val);

	return ret ? ret : sysfs_emit(buf, "%llu\n", val);
}

static const struct mango_mgmt_mac_range *
ethport_regs_range(const struct mango_mgmt_mac_regs *regs, loff_t pos)
{
	u32 i;

	for (i = 0; i < regs->nranges; i++)
		if (pos >= regs->ranges[i].start && pos < regs->ranges[i].end)
			return &regs->ranges[i];
	return NULL;
}

static ssize_t ethport_regs_copy(void __iomem *win, char *buf, loff_t pos,
				 size_t count)
{
	size_t i;

	if (readl(win + MGMT_ETHPORT_MAC_REVISION) == U32_MAX)
		return -EIO;
	for (i = 0; i < count; i += sizeof(__le32)) {
		__le32 val = cpu_to_le32(readl(win + pos + i));

		memcpy(buf + i, &val, sizeof(val));
	}
	if (readl(win + MGMT_ETHPORT_MAC_REVISION) == U32_MAX)
		return -EIO;
	return count;
}

ssize_t mango_mgmt_ethport_set_regs_read(struct mango_mgmt_ethport_set *set,
					 char *buf, loff_t pos, size_t count)
{
	const struct mango_mgmt_mac_range *range = NULL;
	const struct mango_mgmt_mac_regs *regs;
	void __iomem *win;
	ssize_t ret;
	bool seen;

	if ((pos & 3) || (count & 3))
		return -EINVAL;
	if (pos >= set->layout.mac->window)
		return 0;

	down_read(&set->win_lock);
	spin_lock(&set->attach_lock);
	win = set->attach.blocked ? NULL : set->attach.win;
	seen = set->attach.rev_seen;
	regs = set->attach.regs;
	spin_unlock(&set->attach_lock);

	if (!win)
		ret = -ENODEV;
	else if (!ethport_all_followed(set))
		ret = -EOPNOTSUPP;
	else if (seen && !regs)
		ret = -ENXIO;
	else if (!seen || !ethport_all_ready(set))
		ret = -EAGAIN;
	else if (!(range = ethport_regs_range(regs, pos)))
		ret = -EINVAL;
	else
		ret = ethport_regs_copy(win, buf, pos,
					min_t(size_t, count, range->end - pos));
	up_read(&set->win_lock);
	return ret;
}

static ssize_t ethport_regs_file(struct file *filp, struct kobject *kobj,
				 MANGO_COMPAT_BIN_ATTR_ARG *attr, char *buf,
				 loff_t pos, size_t count)
{
	return mango_mgmt_ethport_set_regs_read(
		container_of(attr, struct mango_mgmt_ethport_set, regs_attr),
		buf, pos, count);
}

static ssize_t ethport_type_show(struct device *dev,
				 struct device_attribute *da, char *buf)
{
	const struct mango_mgmt_ethport_set *set =
		container_of(da, struct mango_mgmt_ethport_set, type_attr);

	return sysfs_emit(buf, "%s\n", set->layout.mac->type);
}

void ethport_files_remove(struct mango_mgmt_ethport_set *set)
{
	unsigned int i;

	if (set->type_attr.attr.name) {
		device_remove_file(set->dev, &set->type_attr);
		sysfs_remove_bin_file(&set->dev->kobj, &set->regs_attr);
		set->type_attr.attr.name = NULL;
	}
	for (i = 0; i < set->layout.nports; i++) {
		struct ethport_counters_dir *counters = &set->port[i].counters;

		if (counters->files)
			sysfs_remove_group(&set->dev->kobj, &counters->group);
		kfree(counters->attrs);
		kfree(counters->files);
		counters->attrs = NULL;
		counters->files = NULL;
		counters->events_made = false;
	}
}

static int ethport_mac_files(struct mango_mgmt_ethport_set *set)
{
	int ret;

	sysfs_bin_attr_init(&set->regs_attr);
	set->regs_attr.attr.name = "mac_regs";
	set->regs_attr.attr.mode = 0400;
	set->regs_attr.size = set->layout.mac->window;
	set->regs_attr.read = ethport_regs_file;
	ret = sysfs_create_bin_file(&set->dev->kobj, &set->regs_attr);
	if (ret)
		return ret;

	sysfs_attr_init(&set->type_attr.attr);
	set->type_attr.attr.name = "mac_type";
	set->type_attr.attr.mode = 0444;
	set->type_attr.show = ethport_type_show;
	ret = device_create_file(set->dev, &set->type_attr);
	if (ret) {
		set->type_attr.attr.name = NULL;
		sysfs_remove_bin_file(&set->dev->kobj, &set->regs_attr);
	}
	return ret;
}

static void ethport_file_init(struct mango_mgmt_ethport *port,
			      struct mango_mgmt_ethport_file *file, u16 id)
{
	file->id = id;
	file->port = port;
	sysfs_attr_init(&file->da.attr);
	file->da.attr.name = mango_mgmt_ethport_file_name(id);
	file->da.attr.mode = 0444;
	file->da.show = ethport_file_show;
}

static const struct {
	u16 id;
	bool needs_mac;
} mango_mgmt_ethport_quality[] = {
	{ MGMT_ETHPORT_Q_STORE_EPOCH, false },
	{ MGMT_ETHPORT_Q_PUBLICATION_SEQ, false },
	{ MGMT_ETHPORT_Q_STATS_AGE_MS, true },
	{ MGMT_ETHPORT_Q_STATS_GAPS, false },
	{ MGMT_ETHPORT_Q_STATS_LOWER_BOUND, true },
};

static int ethport_counters_create(struct mango_mgmt_ethport *port)
{
	struct mango_mgmt_ethport_set *set = port->set;
	const struct mango_mgmt_mac *mac = set->layout.mac;
	struct ethport_counters_dir *counters = &port->counters;
	unsigned int nmax = (mac ? mac->ncells : 0) +
			    ARRAY_SIZE(mango_mgmt_ethport_quality) +
			    MGMT_ETHPORT_NEVENTS;
	unsigned int nfiles = 0, nbase, i;
	int ret = -ENOMEM;

	counters->files = kcalloc(nmax, sizeof(*counters->files), GFP_KERNEL);
	counters->attrs =
		kcalloc(nmax + 2, sizeof(*counters->attrs), GFP_KERNEL);
	if (!counters->files || !counters->attrs)
		goto fail;

	for (i = 0; mac && i < mac->ncells; i++)
		if (ethport_cell_open(port, mac->cells[i].id))
			ethport_file_init(port, &counters->files[nfiles++],
					  mac->cells[i].id);
	for (i = 0; i < ARRAY_SIZE(mango_mgmt_ethport_quality); i++)
		if (mac || !mango_mgmt_ethport_quality[i].needs_mac)
			ethport_file_init(port, &counters->files[nfiles++],
					  mango_mgmt_ethport_quality[i].id);
	nbase = nfiles;
	for (i = 0; i < MGMT_ETHPORT_NEVENTS; i++)
		ethport_file_init(port, &counters->files[nfiles++],
				  MGMT_ETHPORT_E_LINK_DOWN + i);

	scnprintf(counters->dir, sizeof(counters->dir), "port%u_counters",
		  port->place.hw_port);
	counters->group.name = counters->dir;
	counters->event_group.name = counters->dir;
	counters->group.attrs = counters->attrs;
	counters->event_group.attrs = counters->attrs + nbase + 1;
	for (i = 0; i < nbase; i++)
		counters->group.attrs[i] = &counters->files[i].da.attr;
	for (i = 0; i < MGMT_ETHPORT_NEVENTS; i++)
		counters->event_group.attrs[i] =
			&counters->files[nbase + i].da.attr;
	ret = sysfs_create_group(&set->dev->kobj, &counters->group);
	if (ret)
		goto fail;
	return 0;

fail:
	kfree(counters->attrs);
	kfree(counters->files);
	counters->attrs = NULL;
	counters->files = NULL;
	return ret;
}

int ethport_files_create(struct mango_mgmt_ethport_set *set)
{
	unsigned int i;
	int ret = 0;

	if (!set->layout.mac)
		return 0;
	for (i = 0; !ret && i < set->layout.nports; i++)
		ret = ethport_counters_create(&set->port[i]);
	if (!ret)
		ret = ethport_mac_files(set);
	if (ret)
		ethport_files_remove(set);
	return ret;
}

static int ethport_counters_events(struct mango_mgmt_ethport *port)
{
	struct ethport_counters_dir *counters = &port->counters;
	int ret;

	if (counters->events_made)
		return 0;
	ret = counters->files ? 0 : ethport_counters_create(port);
	if (!ret)
		ret = sysfs_merge_group(&port->set->dev->kobj,
					&counters->event_group);
	counters->events_made = !ret;
	return ret;
}

static ssize_t ethport_state_show(struct device *dev, void *ctx, u32 hw_port,
				  char *buf)
{
	u8 oper = mango_mgmt_ethport_oper(ctx, ktime_get_boottime_ns());

	return sysfs_emit(buf, "%s\n", mango_mgmt_ethport_oper_words[oper]);
}

void ethport_session_files(struct mango_mgmt_ethport *port)
{
	struct mango_mgmt_ethport_set *set = port->set;

	if (smi_face_state_create(set->dev, &port->session.state_file, "port",
				  port->place.hw_port, ethport_state_show,
				  port))
		dev_warn(set->dev, "hw_port %u: no port state file",
			 port->place.hw_port);
	if (ethport_counters_events(port))
		dev_warn(set->dev, "hw_port %u: no event files",
			 port->place.hw_port);
}
