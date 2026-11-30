// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#include <linux/kthread.h>
#include <linux/sunrpc/stats.h>

#include <mango_compat/sunrpc.h>

#include "rpc.h"
#include "internal.h"
#include "../dev.h"

struct mango_mgmt_device_entry *mango_mgmt_rpc_server_ctx;

void mango_mgmt_rpc_set_server_entry(struct mango_mgmt_device_entry *entry)
{
	WRITE_ONCE(mango_mgmt_rpc_server_ctx, entry);
}

static int mango_mgmt_svc_threadfn(void *data)
{
	struct svc_rqst *rqstp = data;

	mango_compat_svc_thread_init_ok(rqstp);

	while (!mango_compat_svc_thread_should_stop(rqstp))
		mango_compat_svc_recv_one(rqstp);

	svc_exit_thread(rqstp);
	return 0;
}

#ifdef MANGO_COMPAT_PG_AUTH_RETURNS_ENUM
static enum svc_auth_status mango_mgmt_svc_authenticate(struct svc_rqst *rqstp)
{
	return SVC_OK;
}
#else
static int mango_mgmt_svc_authenticate(struct svc_rqst *rqstp)
{
	return SVC_OK;
}
#endif

static const struct svc_version
	*mango_mgmt_svc_versions[MANGO_MGMT_RPC_VERSION + 1];

#ifdef MANGO_COMPAT_SVC_PROGRAM_HAS_PG_STATS
static struct svc_stat mango_mgmt_svc_stats;
#endif

static struct svc_program mango_mgmt_svc_program = {
	.pg_prog = MANGO_MGMT_RPC_PROGRAM,
	.pg_nvers = ARRAY_SIZE(mango_mgmt_svc_versions),
	.pg_vers = mango_mgmt_svc_versions,
	.pg_name = "mango_mgmt",
	.pg_class = "mango",
#ifdef MANGO_COMPAT_SVC_PROGRAM_HAS_PG_STATS
	.pg_stats = &mango_mgmt_svc_stats,
#endif
	.pg_authenticate = mango_mgmt_svc_authenticate,
	.pg_init_request = svc_generic_init_request,
	.pg_rpcbind_set = svc_generic_rpcbind_set,
};

int mango_mgmt_rpc_server_init(struct mango_mgmt_dev *dev,
			       struct mango_mgmt_rpc *rpc,
			       unsigned short listen_port,
			       const struct svc_version *version)
{
	struct svc_serv *serv;
	int ret;

	mango_mgmt_svc_versions[MANGO_MGMT_RPC_VERSION] = version;

	serv = MANGO_COMPAT_SVC_CREATE(&mango_mgmt_svc_program,
				       RPCSVC_MAXPAYLOAD,
				       mango_mgmt_svc_threadfn);
	if (!serv) {
		dev_err(dev->dev, "RPC: svc_create failed\n");
		return -ENOMEM;
	}

	ret = svc_xprt_create(serv, "tcp", &init_net, PF_INET, listen_port, 0,
			      NULL);
	if (ret < 0) {
		dev_err(dev->dev, "RPC: TCP listener on port %u failed (%d)\n",
			listen_port, ret);
		mango_compat_svc_serv_free(&serv);
		return ret;
	}

	ret = mango_compat_svc_set_num_threads(serv, 1);
	if (ret < 0) {
		dev_err(dev->dev, "RPC: svc_set_num_threads failed (%d)\n",
			ret);
		mango_compat_svc_xprt_destroy_all(serv, &init_net);
		mango_compat_svc_serv_free(&serv);
		return ret;
	}

	rpc->serv = serv;

	dev_info(dev->dev, "RPC server: listening on port %u\n", listen_port);
	return 0;
}

void mango_mgmt_rpc_server_exit(struct mango_mgmt_rpc *rpc)
{
	if (!rpc->serv)
		return;

	mango_compat_svc_set_num_threads(rpc->serv, 0);

	mango_compat_svc_xprt_destroy_all(rpc->serv, &init_net);
	mango_compat_svc_serv_free(&rpc->serv);
	rpc->serv = NULL;
}
