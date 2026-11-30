// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_MGMT_API_H_
#define _MANGO_MGMT_API_H_

#include <linux/types.h>

struct pci_dev;

struct mango_mgmt_dev;
struct xdr_stream;

enum mango_mgmt_prj {
	MANGO_MGMT_PRJ_META = 0,
	MANGO_MGMT_PRJ_PCC = 1,
	MANGO_MGMT_PRJ_MAX,
};

#define MANGO_MGMT_MAX_PORTS 2

#define MANGO_MGMT_RPC_MAX_BODY_WORDS 256

struct mango_mgmt_rpc_res {
	s32 status;
};

enum mango_mgmt_rpc_scope {
	MANGO_MGMT_SCOPE_DEVID,
	MANGO_MGMT_SCOPE_PORT,
};

struct mango_mgmt_proc_desc {
	enum mango_mgmt_rpc_scope scope;
	int (*handler)(void *priv, const void *args, void *res);
	int (*arg_decode)(struct xdr_stream *xdr, void *out);
	int (*arg_encode)(struct xdr_stream *xdr, const void *in);
	int (*res_decode)(struct xdr_stream *xdr, void *out);
	int (*res_encode)(struct xdr_stream *xdr, const void *in);
	size_t arg_size;
	size_t res_size;
	const char *name;
};

int __mango_mgmt_register_project(u32 prj_id,
				  const struct mango_mgmt_proc_desc *ops,
				  unsigned int n_ops, struct module *owner);
#define mango_mgmt_register_project(prj_id, ops, n_ops)                        \
	__mango_mgmt_register_project((prj_id), (ops), (n_ops), THIS_MODULE)

void mango_mgmt_unregister_project(u32 prj_id);

int mango_mgmt_attach_devid(u32 prj_id, int devid, void *priv);

void mango_mgmt_detach_devid(u32 prj_id, int devid);

int mango_mgmt_attach_port(u32 prj_id, int devid, u32 port, void *priv);

void mango_mgmt_detach_port(u32 prj_id, int devid, u32 port);

int mango_mgmt_rpc_call(int devid, u32 prj_id, u32 proj_op,
			const struct mango_mgmt_proc_desc *desc,
			const void *args, void *res);

bool mango_mgmt_check_soc_prj_devid(int devid, u32 prj_id);

bool mango_mgmt_check_soc_prj_port(int devid, u32 prj_id, u32 port);

#define MANGO_MGMT_PCIE_ADDR_PREFIX "pcie:"

enum mango_mgmt_shell_block {
	MANGO_MGMT_SHELL_SYSMAN_AGN = 0,
	MANGO_MGMT_SHELL_SYSMAN_DED0,
	MANGO_MGMT_SHELL_SYSMAN_DED1,
	MANGO_MGMT_SHELL_PFCH_TAG0,
	MANGO_MGMT_SHELL_PFCH_TAG1,
	MANGO_MGMT_SHELL_BLOCK_NUM,
};
int mango_mgmt_shell_read32(const char *mgmt_addr,
			    enum mango_mgmt_shell_block blk, u64 off, u32 *val);
int mango_mgmt_shell_write32(const char *mgmt_addr,
			     enum mango_mgmt_shell_block blk, u64 off, u32 val);

int mango_mgmt_get_device_count(void);
bool mango_mgmt_device_is_ready(int devid);

int mango_mgmt_get_devid(const char *mgmt_addr);

bool mango_mgmt_pcie_manages(struct pci_dev *pdev);

struct device *mango_mgmt_smi_platform_device(void);

bool mango_mgmt_pcie_is_mgmt(struct pci_dev *pdev);

enum mango_mgmt_service_state {
	MANGO_MGMT_SVC_NONE = 0,
	MANGO_MGMT_SVC_UNBOUND,
	MANGO_MGMT_SVC_FOREIGN,
	MANGO_MGMT_SVC_DEAD,
	MANGO_MGMT_SVC_READY,
};

enum mango_mgmt_service_state mango_mgmt_pcie_service(struct pci_dev *pdev);

bool mango_mgmt_pcie_is_soc(struct pci_dev *pdev);

int mango_mgmt_get_soc_ip(int devid, __be32 *ip_addr, __be32 *netmask);

int mango_mgmt_read_eeprom(int devid, u8 *buf, u16 len, u8 offset);
int mango_mgmt_write_eeprom(int devid, u8 *buf, u16 len, u8 offset);

int mango_mgmt_update_eeprom(int devid, u8 offset, u8 mask, u8 bits);

#endif
