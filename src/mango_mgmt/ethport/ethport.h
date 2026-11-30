/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef MANGO_MGMT_ETHPORT_H
#define MANGO_MGMT_ETHPORT_H

#include <linux/types.h>

struct device;
struct pf_dev_struct;
struct mango_mgmt_ethport_layout;
struct mango_mgmt_ethport_set;
struct smi_call_result;
struct smi_ioc_port_set;

extern const struct mango_mgmt_ethport_layout mango_mgmt_ethport_layout_links;
extern const struct mango_mgmt_ethport_layout
	mango_mgmt_ethport_layout_dcmac_2x200g;

struct mango_mgmt_ethport_set *
mango_mgmt_ethport_set_create(struct device *dev,
			      const struct mango_mgmt_ethport_layout *fallback,
			      struct pf_dev_struct *pf_dev, bool needs_handle);
void mango_mgmt_ethport_set_destroy(struct mango_mgmt_ethport_set *set);
void mango_mgmt_ethport_set_attach(struct mango_mgmt_ethport_set *set,
				   struct pf_dev_struct *pf_dev,
				   void __iomem *win, u64 len);
void mango_mgmt_ethport_set_block(struct mango_mgmt_ethport_set *set);
void mango_mgmt_ethport_set_detach(struct mango_mgmt_ethport_set *set);

int mango_mgmt_ethport_host_set(struct pf_dev_struct *pf_dev,
				const struct smi_ioc_port_set *in,
				struct smi_call_result *out);

void mango_mgmt_ethport_intents_free(void);

#endif
