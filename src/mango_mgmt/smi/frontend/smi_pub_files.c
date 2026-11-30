// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/device.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/stddef.h>
#include <linux/string.h>
#include <linux/sysfs.h>

#include "core/smi_rpc.h"

#include "smi_pub_files.h"
#include "smi_tlv.h"
#include "smi_top.h"
#include "smi_uapi_v2.h"

#define SMI_PUB_NAME_BYTES sizeof_field(struct smi_desc_section, name)

static bool smi_pub_name_ok(const char *name)
{
	size_t len = strnlen(name, SMI_PUB_NAME_BYTES);

	return len && (len < SMI_PUB_NAME_BYTES) && (name[0] >= 'a') &&
	       (name[0] <= 'z') &&
	       (strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789_") == len) &&
	       !memchr_inv(name + len, 0, SMI_PUB_NAME_BYTES - len);
}

static bool smi_pub_section_named(const struct smi_desc_section *sect,
				  size_t rec_len)
{
	return (rec_len >= SMI_DESC_SECTION_NAMED_BYTES) &&
	       (sect->flags & SMI_DESC_SECTION_PUBLIC_MASK) &&
	       smi_pub_name_ok(sect->name) &&
	       (sect->len <= SMI_PUB_FILE_MAX_BYTES) &&
	       strncmp(sect->name, SMI_PUB_NAME_PORT_DESC, SMI_PUB_NAME_BYTES);
}

static bool smi_pub_name_twice(const struct smi_pub_files *files,
			       unsigned int cnt, unsigned int idx)
{
	unsigned int other;

	for (other = 0; other < cnt; other++)
		if ((other != idx) &&
		    !strcmp(files->names[other], files->names[idx]))
			return true;
	return false;
}

static ssize_t smi_pub_file_read(struct file *filp, struct kobject *kobj,
				 MANGO_COMPAT_BIN_ATTR_ARG *attr, char *buf,
				 loff_t pos, size_t count)
{
	const struct smi_pub_file_src *src = attr->private;
	struct pf_dev_struct *pf_dev;
	int ret = -ESHUTDOWN;

	if (pos)
		return -EINVAL;
	if (count < attr->size)
		return -EMSGSIZE;
	pf_dev = smi_pf_dev_get(src->pf_dev);
	if (!pf_dev)
		return ret;
	if (!smi_pub_stopped(pf_dev)) {
		ret = 0;
		if (src->rec)
			memcpy(buf, src->rec->body, attr->size);
		else
			ret = smi_pub_section_read(pf_dev, src->kind, src->inst,
						   0, buf, attr->size);
	}
	put_pf_dev_entry(pf_dev);
	return ret ? ret : (ssize_t)attr->size;
}

static void smi_pub_file_set(struct smi_pub_files *files, unsigned int idx,
			     const char *name,
			     const struct smi_pub_file_src *src, size_t size)
{
	struct bin_attribute *bin = &files->bins[idx];

	files->srcs[idx] = *src;
	scnprintf(files->names[idx], sizeof(files->names[0]), "%s.%u", name,
		  src->inst);
	sysfs_bin_attr_init(bin);
	bin->attr.name = files->names[idx];
	bin->attr.mode = 0444;
	bin->size = size;
	bin->read = smi_pub_file_read;
	bin->private = &files->srcs[idx];
}

static void smi_pub_files_free(struct smi_pub_files *files)
{
	kfree(files->ptrs);
	kfree(files->srcs);
	kfree(files->names);
	kfree(files->bins);
	memset(files, 0, sizeof(*files));
}

int smi_pub_files_create(struct pf_dev_struct *pf_dev,
			 const struct smi_desc_chain *chain,
			 struct smi_pub_files *files)
{
	static const struct smi_desc_chain none;
	const struct smi_desc_ref *ref;
	unsigned int idx, slots = 0;
	uint32_t at = 0;
	size_t cap;
	int ret;

	if (!chain)
		chain = &none;
	cap = smi_desc_stated(chain, SMI_DESC_SECTION) +
	      smi_desc_stated(chain, SMI_DESC_PORT);
	files->bins = kcalloc(cap, sizeof(*files->bins), GFP_KERNEL);
	files->names = kcalloc(cap, sizeof(*files->names), GFP_KERNEL);
	files->srcs = kcalloc(cap, sizeof(*files->srcs), GFP_KERNEL);
	files->ptrs = kcalloc(cap + 1, sizeof(*files->ptrs), GFP_KERNEL);
	if (!files->bins || !files->names || !files->srcs || !files->ptrs) {
		smi_pub_files_free(files);
		return -ENOMEM;
	}

	while ((ref = smi_desc_each(chain, SMI_DESC_SECTION, &at))) {
		struct smi_desc_section sect;
		int len;

		smi_desc_copy(&sect, sizeof(sect), ref->body, ref->len);
		len = smi_pub_section_len(pf_dev, sect.kind, sect.inst);
		if (len < 0)
			continue;
		if (!smi_pub_section_named(&sect, ref->len)) {
			if (sect.flags & SMI_DESC_SECTION_PUBLIC_MASK)
				dev_warn_once(
					pf_dev->dev,
					"smi_pub: public section 0x%x/%u names no file",
					sect.kind, sect.inst);
			continue;
		}
		smi_pub_file_set(
			files, slots++, sect.name,
			&(struct smi_pub_file_src){ .pf_dev = pf_dev,
						    .kind = sect.kind,
						    .inst = sect.inst },
			len);
	}
	for (idx = 0; idx < slots; idx++) {
		if (smi_pub_name_twice(files, slots, idx))
			dev_warn_once(pf_dev->dev,
				      "smi_pub: %s stated twice: no file",
				      files->names[idx]);
		else
			files->ptrs[files->cnt++] = &files->bins[idx];
	}
	at = 0;
	while (pf_dev->facts.ports_whole &&
	       (ref = smi_desc_each(chain, SMI_DESC_PORT, &at))) {
		smi_pub_file_set(
			files, slots, SMI_PUB_NAME_PORT_DESC,
			&(struct smi_pub_file_src){
				.pf_dev = pf_dev,
				.rec = ref,
				.inst = ref->body[offsetof(struct smi_desc_port,
							   hw_port)] },
			ref->len);
		files->ptrs[files->cnt++] = &files->bins[slots++];
	}

	files->group.name = SMI_PUB_DIR;
	files->group.bin_attrs = files->ptrs;
	ret = sysfs_create_group(&pf_dev->dev->kobj, &files->group);
	if (ret)
		smi_pub_files_free(files);
	return ret;
}

void smi_pub_files_remove(struct pf_dev_struct *pf_dev,
			  struct smi_pub_files *files)
{
	if (!files->ptrs)
		return;
	sysfs_remove_group(&pf_dev->dev->kobj, &files->group);
	smi_pub_files_free(files);
}
