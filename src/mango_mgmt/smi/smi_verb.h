/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_VERB_H
#define SMI_VERB_H

#include <linux/errno.h>
#include <linux/types.h>

#include "contract/smi/smi_abi.h"
#include "contract/smi/smi_abi_v2.h"

struct smi_verb_req {
	uint16_t opcode;
	uint8_t ctx;
	bool user;
	const void *head;
	uint32_t hdr_len;
	const void *data;
	uint32_t data_len;
	void *out_data;
	uint32_t out_data_cap;
	const char *name;
	bool refusal_is_answer;
};

struct smi_attempt {
	bool refused;
	bool sent;
	bool answered;
};

struct smi_verb_ans {
	struct smi_attempt attempt;
	uint8_t status;
	uint8_t reason;
	bool data_lost;
	uint32_t val;
	uint32_t data_len;
};

static inline uint32_t smi_verb_chunk(const struct smi_desc_verb *verb)
{
	return verb->off_align
		       ? (verb->in_max / verb->off_align) * verb->off_align
		       : verb->in_max;
}

static inline bool smi_verb_for_user(const struct smi_desc_verb *verb)
{
	return (verb->scope >= SMI_SCOPE_CONFIG) &&
	       (verb->scope <= SMI_SCOPE_DEBUG_FULL);
}

static inline int smi_v2_status_to_errno(u8 status)
{
	switch (status) {
	case SMI_V2_STATUS_SUCCESS:
		return 0;
	case SMI_V2_STATUS_INVALID_VALUE:
		return -EINVAL;
	case SMI_V2_STATUS_BAD_OPCODE:
		return -EOPNOTSUPP;
	case SMI_V2_STATUS_BAD_LENGTH:
	case SMI_V2_STATUS_BAD_FIELD:
	case SMI_V2_STATUS_ACCEPTED:
		return -EPROTO;
	case SMI_V2_STATUS_NO_RESOURCE:
		return -ENOBUFS;
	case SMI_V2_STATUS_STALE:
		return -ESTALE;
	case SMI_V2_STATUS_CONFLICT:
	case SMI_V2_STATUS_BUSY:
		return -EALREADY;
	case SMI_V2_STATUS_NOT_READY:
		return -ENODATA;
	case SMI_V2_STATUS_CONGESTED:
	case SMI_V2_STATUS_QUIESCING:
	case SMI_V2_STATUS_RESYNC:
		return -EAGAIN;
	case SMI_V2_STATUS_OUT_OF_SERVICE:
	case SMI_V2_STATUS_FAILURE:
		return -EIO;
	case SMI_V2_STATUS_TIMEOUT:
		return -ETIMEDOUT;
	case SMI_V2_STATUS_VERIFY_FAILED:
		return -EBADMSG;
	}

	switch (SMI_V2_STATUS_CLASS(status)) {
	case SMI_V2_CLASS_REFUSED:
		return -EINVAL;
	case SMI_V2_CLASS_RETRY:
		return -EAGAIN;
	case SMI_V2_CLASS_FAILED:
		return -EIO;
	default:
		return -EPROTO;
	}
}

#endif
