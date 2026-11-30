/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_MGMT_API_INTERNAL_H_
#define _MANGO_MGMT_API_INTERNAL_H_

#include <linux/types.h>
#include <linux/xarray.h>
#include <linux/mutex.h>
#include <linux/kthread.h>
#include <linux/rcupdate.h>

#include "../mango_mgmt_api.h"
#include "../dev.h"

struct rpc_clnt;
struct svc_serv;
struct svc_version;

extern struct xarray mango_mgmt_device_xa;

struct mango_mgmt_rpc {
	struct rpc_clnt *clnt;
	struct svc_serv *serv;
};

struct mango_mgmt_device_entry {
	struct mango_mgmt_dev *mgmt_dev;
	int devid;

	struct mango_mgmt_rpc fwd_rpc;
	struct task_struct *rpc_startup_thread;

	void __rcu *inst_devid[MANGO_MGMT_PRJ_MAX];
	void __rcu *inst_port[MANGO_MGMT_PRJ_MAX][MANGO_MGMT_MAX_PORTS];
};

struct mango_mgmt_rpc_call_argp {
	u32 prj_id;
	u32 proj_op;
	const struct mango_mgmt_proc_desc *desc;
	const void *args_typed;
};

struct mango_mgmt_rpc_call_resp {
	const struct mango_mgmt_proc_desc *desc;
	void *res_typed;
};

const struct rpc_procinfo *mango_mgmt_get_rpc_call_procinfo(void);

int mango_mgmt_meta_module_init(void);
void mango_mgmt_meta_module_exit(void);
int mango_mgmt_meta_attach_dev(struct mango_mgmt_device_entry *entry);
void mango_mgmt_meta_detach_dev(struct mango_mgmt_device_entry *entry);

struct mango_mgmt_project {
	const struct mango_mgmt_proc_desc *ops;
	unsigned int n_ops;
	struct module *owner;
};

extern struct mango_mgmt_project __rcu *mango_mgmt_projects[MANGO_MGMT_PRJ_MAX];
extern struct mutex mango_mgmt_projects_lock;

int mango_mgmt_rpc_client_init(struct mango_mgmt_dev *dev,
			       struct mango_mgmt_rpc *rpc, __be32 remote_ip,
			       unsigned short remote_port);
void mango_mgmt_rpc_client_exit(struct mango_mgmt_rpc *rpc);

int mango_mgmt_rpc_server_init(struct mango_mgmt_dev *dev,
			       struct mango_mgmt_rpc *rpc,
			       unsigned short listen_port,
			       const struct svc_version *version);
void mango_mgmt_rpc_server_exit(struct mango_mgmt_rpc *rpc);

extern const struct svc_version mango_mgmt_fwd_svc_version;

extern struct mango_mgmt_device_entry *mango_mgmt_rpc_server_ctx;
void mango_mgmt_rpc_set_server_entry(struct mango_mgmt_device_entry *entry);

#endif
