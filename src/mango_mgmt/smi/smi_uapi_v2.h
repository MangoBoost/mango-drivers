/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _UAPI_SMI_UAPI_V2_H
#define _UAPI_SMI_UAPI_V2_H

#include <linux/ioctl.h>
#include <linux/types.h>

#define SMI_UAPI_IOC_MAGIC 'a'

enum smi_rpc_scope {
	SMI_RPC_CONFIGURATION = 0,
	SMI_RPC_DEBUG_READ_ONLY = 1,
	SMI_RPC_DEBUG_WRITE = 2,
	SMI_RPC_DEBUG_WRITE_FULL = 3,
};

struct smi_call_req {
	__u16 opcode;
	__u16 rsvd0;
	__u32 rsvd1;
};

#define SMI_CALL_OUT_CUT 0x01u
#define SMI_CALL_OUT_LOST 0x02u

struct smi_call_result {
	__u8 answered;
	__u8 status;
	__u8 reason;
	__u8 flags;
	__u32 val;
	__u32 out_len;
	__u32 rsvd;
};

#define SMI_PUB_DIR "smi_pub"
#define SMI_PUB_NAME_PORT_DESC "port_desc"

struct smi_ioc_info {
	__u32 size;
	__u32 flags;
	__u32 out_device_type;
	__u32 data_len;
	__aligned_u64 data;
};

struct smi_ioc_call {
	__u32 size;
	__u32 scope;
	__u32 in_len;
	__u32 out_len;
	__aligned_u64 in;
	__aligned_u64 out;
};

#define SMI_PORT_SET_ADMIN 0x1u
#define SMI_PORT_SET_FEC 0x2u
#define SMI_PORT_SET_PAUSE 0x4u
#define SMI_PORT_SET_SPEED 0x8u
#define SMI_PORT_SET_ALL 0xfu

struct smi_ioc_port_set {
	__u32 expected_config_seq;
	__u32 expected_module_epoch;
	__u32 speed_mbps;
	__u8 hw_port;
	__u8 mask;
	__u8 admin;
	__u8 pause;
	__u8 fec;
	__u8 rsvd[3];
	struct smi_call_result result;
};

#define SMI_IOC_INFO _IOWR(SMI_UAPI_IOC_MAGIC, 19, struct smi_ioc_info)
#define SMI_IOC_CALL _IOWR(SMI_UAPI_IOC_MAGIC, 20, struct smi_ioc_call)
#define SMI_IOC_PORT_SET _IOWR(SMI_UAPI_IOC_MAGIC, 21, struct smi_ioc_port_set)

#endif
