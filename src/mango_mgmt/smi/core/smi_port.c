// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/errno.h>
#include <linux/kernel.h>

#include "contract/smi/smi_abi_v2_kernel.h"

#include "smi_host.h"
#include "smi_port.h"
#include "smi_pub_sect.h"
#include "smi_rpc.h"
#include "smi_top.h"

const struct smi_desc_port *smi_port_desc(struct pf_dev_struct *pf_dev,
					  u32 hw_port)
{
	uint32_t i, cnt;
	const struct smi_desc_port *recs = smi_desc_port_records(pf_dev, &cnt);

	for (i = 0; i < cnt; i++)
		if (recs[i].hw_port == hw_port)
			return &recs[i];
	return NULL;
}

int smi_port_status_len(struct pf_dev_struct *pf_dev, u32 hw_port)
{
	return smi_pub_section_len(pf_dev, SMI_SECTION_PORT_STATUS,
				   (uint16_t)hw_port);
}

int smi_port_link_record(struct pf_dev_struct *pf_dev, int hw_port, long *val,
			 uint8_t *status, bool *fresh, uint8_t *num_links)
{
	struct smi_pub_port_status st;
	const struct smi_desc_port *port;
	uint32_t cnt;
	int ret;

	port = smi_port_desc(pf_dev, hw_port);
	if (!port)
		return -ENODATA;
	ret = smi_port_status_head(pf_dev, hw_port, &st);
	if (!ret)
		ret = smi_port_status_ok(&st, sizeof(st));
	if (ret)
		return ret;

	if (!(st.valid & SMI_PORT_VALID_MODULE))
		return -EAGAIN;
	if (port->cage > SMI_QSFP_LINK_CAGE_MASK)
		return -ENODATA;

	*val = smi_qsfp_link_pack(port->cage,
				  st.module & SMI_PORT_MOD_PRESENT_MASK,
				  st.oper == SMI_PORT_OPER_UP,
				  st.speed_mbps / 1000);
	if (status)
		*status = SMI_SENSOR_STATUS_VALID;
	if (fresh)
		*fresh = true;
	if (num_links) {
		(void)smi_desc_port_records(pf_dev, &cnt);
		*num_links = (uint8_t)cnt;
	}
	return 0;
}

int smi_port_status_head(struct pf_dev_struct *pf_dev, u32 hw_port,
			 struct smi_pub_port_status *st)
{
	int len = smi_port_status_len(pf_dev, hw_port);

	memset(st, 0, sizeof(*st));
	if (len < 0)
		return len;
	if (len < SMI_PUB_PORT_STATUS_MIN_BYTES)
		return -EMSGSIZE;
	return smi_port_status(pf_dev, hw_port, st,
			       min_t(size_t, len, sizeof(*st)));
}

int smi_port_status(struct pf_dev_struct *pf_dev, u32 hw_port, void *buf,
		    size_t len)
{
	return smi_pub_section_read(pf_dev, SMI_SECTION_PORT_STATUS,
				    (uint16_t)hw_port, 0, buf, len);
}

int smi_port_errno(u8 status, u8 reason)
{
	if (status == SMI_V2_STATUS_CONFLICT)
		return -ENOLCK;
	if (status != SMI_V2_STATUS_BUSY)
		return smi_v2_status_to_errno(status);
	switch (reason) {
	case SMI_PORT_REASON_APPLYING:
	case SMI_PORT_REASON_RECOVERING:
	case SMI_PORT_REASON_RUNNING:
		return -EBUSY;
	default:
		return -EINPROGRESS;
	}
}

int smi_port_config(struct pf_dev_struct *pf_dev, u32 hw_port,
		    const struct smi_port_config *req, bool user,
		    struct smi_verb_ans *ans)
{
	struct smi_v2_port_config_in in = { .port.hw_port = hw_port,
					    .config = *req };
	struct smi_verb_req vreq = { .opcode = SMI_V2_OPCODE_PORT_CONFIG,
				     .head = &in,
				     .hdr_len = sizeof(in),
				     .name = "port_config",
				     .refusal_is_answer = true,
				     .user = user };

	return smi_verb_call(pf_dev, &vreq, ans);
}

int smi_port_request_set(struct pf_dev_struct *pf_dev,
			 const struct smi_ioc_port_set *in,
			 struct smi_call_result *out)
{
	const struct smi_host_ops *host = smi_host();

	return host ? host->port_set(pf_dev, in, out) : -EOPNOTSUPP;
}
