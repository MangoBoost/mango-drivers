/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_PORT_H
#define SMI_PORT_H

#include <linux/types.h>

struct pf_dev_struct;
struct smi_call_result;
struct smi_desc_port;
struct smi_ioc_port_set;
struct smi_port_config;
struct smi_pub_port_status;
struct smi_verb_ans;

const struct smi_desc_port *smi_port_desc(struct pf_dev_struct *pf_dev,
					  u32 hw_port);

int smi_port_status_len(struct pf_dev_struct *pf_dev, u32 hw_port);

int smi_port_link_record(struct pf_dev_struct *pf_dev, int hw_port, long *val,
			 uint8_t *status, bool *fresh, uint8_t *num_links);

int smi_port_status_head(struct pf_dev_struct *pf_dev, u32 hw_port,
			 struct smi_pub_port_status *st);

int smi_port_status(struct pf_dev_struct *pf_dev, u32 hw_port, void *buf,
		    size_t len);

int smi_port_config(struct pf_dev_struct *pf_dev, u32 hw_port,
		    const struct smi_port_config *req, bool user,
		    struct smi_verb_ans *ans);

int smi_port_errno(u8 status, u8 reason);

int smi_port_request_set(struct pf_dev_struct *pf_dev,
			 const struct smi_ioc_port_set *in,
			 struct smi_call_result *out);

#endif
