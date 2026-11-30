/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_PUB_FILES_H
#define SMI_PUB_FILES_H

#include <linux/sysfs.h>
#include <linux/types.h>

#include <mango_compat/sysfs.h>

struct pf_dev_struct;
struct smi_desc_chain;
struct smi_desc_ref;

struct smi_pub_file_src {
	struct pf_dev_struct *pf_dev;
	const struct smi_desc_ref *rec;
	uint16_t kind;
	uint16_t inst;
};

struct smi_pub_files {
	struct attribute_group group;
	struct bin_attribute *bins;
	MANGO_COMPAT_GROUP_BIN_ATTR **ptrs;
	char (*names)[24];
	struct smi_pub_file_src *srcs;
	unsigned int cnt;
};

int smi_pub_files_create(struct pf_dev_struct *pf_dev,
			 const struct smi_desc_chain *chain,
			 struct smi_pub_files *files);
void smi_pub_files_remove(struct pf_dev_struct *pf_dev,
			  struct smi_pub_files *files);

#endif
