// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#include <linux/module.h>
#include <linux/sunrpc/clnt.h>
#include <linux/rcupdate.h>

#include "rpc.h"
#include "internal.h"
#include "../dev.h"

static struct rpc_stat mango_mgmt_rpc_clnt_stats;

static const struct rpc_version *mango_mgmt_rpc_versions[] = {
	[MANGO_MGMT_RPC_VERSION] = NULL,
};

static const struct rpc_program mango_mgmt_rpc_program = {
	.name = "mango_mgmt",
	.number = MANGO_MGMT_RPC_PROGRAM,
	.nrvers = ARRAY_SIZE(mango_mgmt_rpc_versions),
	.version = mango_mgmt_rpc_versions,
	.stats = &mango_mgmt_rpc_clnt_stats,
};

static unsigned int fwd_clnt_counts[MANGO_MGMT_RPC_NPROC];

static const struct rpc_version mango_mgmt_fwd_clnt_version = {
	.number = MANGO_MGMT_RPC_VERSION,
	.nrprocs = MANGO_MGMT_RPC_NPROC,
	.procs = mango_mgmt_fwd_procs,
	.counts = fwd_clnt_counts,
};

int mango_mgmt_rpc_client_init(struct mango_mgmt_dev *dev,
			       struct mango_mgmt_rpc *rpc, __be32 remote_ip,
			       unsigned short remote_port)
{
	struct sockaddr_in addr = {
		.sin_family = AF_INET,
		.sin_addr.s_addr = remote_ip,
		.sin_port = htons(remote_port),
	};
	struct rpc_create_args args = {
		.net = &init_net,
		.protocol = IPPROTO_TCP,
		.address = (struct sockaddr *)&addr,
		.addrsize = sizeof(addr),
		.servername = "mango_mgmt",
		.program = &mango_mgmt_rpc_program,
		.version = MANGO_MGMT_RPC_VERSION,
		.authflavor = RPC_AUTH_NULL,
		.flags = RPC_CLNT_CREATE_NOPING | RPC_CLNT_CREATE_NONPRIVPORT,
	};
	struct rpc_clnt *clnt;

	mango_mgmt_rpc_versions[MANGO_MGMT_RPC_VERSION] =
		&mango_mgmt_fwd_clnt_version;

	clnt = rpc_create(&args);
	if (IS_ERR(clnt)) {
		dev_err(dev->dev, "RPC: rpc_create failed (%ld)\n",
			PTR_ERR(clnt));
		return PTR_ERR(clnt);
	}

	rpc->clnt = clnt;

	dev_info(dev->dev, "RPC client: connected to port %u\n", remote_port);
	return 0;
}

void mango_mgmt_rpc_client_exit(struct mango_mgmt_rpc *rpc)
{
	if (rpc->clnt) {
		rpc_shutdown_client(rpc->clnt);
		rpc->clnt = NULL;
	}
}

int mango_mgmt_rpc_call(int devid, u32 prj_id, u32 proj_op,
			const struct mango_mgmt_proc_desc *desc,
			const void *args, void *res)
{
	struct mango_mgmt_device_entry *entry;
	struct mango_mgmt_rpc_call_argp argp;
	struct mango_mgmt_rpc_call_resp resp;
	struct rpc_clnt *clnt;
	struct rpc_message msg = {};
	int ret;

	if (!desc || !res)
		return -EINVAL;
	if (prj_id >= MANGO_MGMT_PRJ_MAX)
		return -EINVAL;

	entry = xa_load(&mango_mgmt_device_xa, devid);
	if (!entry)
		return -ENODEV;
	clnt = entry->fwd_rpc.clnt;
	if (!clnt)
		return -ENOLINK;

	argp.prj_id = prj_id;
	argp.proj_op = proj_op;
	argp.desc = desc;
	argp.args_typed = args;

	resp.desc = desc;
	resp.res_typed = res;

	msg.rpc_proc = mango_mgmt_get_rpc_call_procinfo();
	msg.rpc_argp = &argp;
	msg.rpc_resp = &resp;

	ret = rpc_call_sync(clnt, &msg, 0);
	if (ret)
		return ret;

	return ((struct mango_mgmt_rpc_res *)res)->status;
}
EXPORT_SYMBOL_GPL(mango_mgmt_rpc_call);
