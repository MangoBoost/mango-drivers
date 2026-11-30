/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_HOST_H
#define SMI_HOST_H

#include <linux/types.h>

struct device;
struct pf_dev_struct;
struct smi_call_result;
struct smi_ioc_port_set;

struct smi_host_ops {
	int (*attach)(struct device *dev, struct pf_dev_struct *pf_dev,
		      void **ctx);
	void (*detach)(void *ctx);
	int (*port_set)(struct pf_dev_struct *pf_dev,
			const struct smi_ioc_port_set *in,
			struct smi_call_result *out);
};

void smi_set_host(const struct smi_host_ops *ops);
const struct smi_host_ops *smi_host(void);

#endif
