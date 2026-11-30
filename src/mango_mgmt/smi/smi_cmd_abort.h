/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef SMI_CMD_ABORT_H
#define SMI_CMD_ABORT_H

#include <linux/errno.h>
#include <linux/types.h>

enum smi_cmd_abort_reason {
	SMI_CMD_ABORT_SIGNAL = 0,
	SMI_CMD_ABORT_QUIESCE,
	SMI_CMD_ABORT_SHUTDOWN,
	SMI_CMD_ABORT_NODEV,
	SMI_CMD_ABORT_MAX
};

static inline enum smi_cmd_abort_reason smi_cmd_abort_reason(int ret)
{
	switch (ret) {
	case -EINTR:
		return SMI_CMD_ABORT_SIGNAL;
	case -ECANCELED:
		return SMI_CMD_ABORT_QUIESCE;
	case -ESHUTDOWN:
		return SMI_CMD_ABORT_SHUTDOWN;
	case -ENODEV:
		return SMI_CMD_ABORT_NODEV;
	default:
		return SMI_CMD_ABORT_MAX;
	}
}

static inline bool smi_cmd_aborted(int ret)
{
	return smi_cmd_abort_reason(ret) != SMI_CMD_ABORT_MAX;
}

static inline bool smi_cmd_aborted_after_submit(int ret)
{
	return ret == -ESHUTDOWN;
}

#endif
