// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2025, MangoBoost, Inc. All rights reserved.
 */

#include <linux/slab.h>
#include <linux/module.h>
#include <linux/sunrpc/svc.h>
#include <linux/sunrpc/xdr.h>
#include <linux/sunrpc/clnt.h>
#include <linux/rcupdate.h>

#include <mango_compat/sunrpc.h>

#include "rpc.h"
#include "internal.h"
#include "meta.h"
#include "../mango_mgmt_rpc_macros.h"

struct mango_mgmt_svc_argp {
	u32 prj_id;
	u32 proj_op;
	void *body;
	int (*handler)(void *priv, const void *args, void *res);
	int (*res_encode)(struct xdr_stream *xdr, const void *in);
	enum mango_mgmt_rpc_scope scope;
	struct module *owner;
	__be32 decode_status;
};

struct mango_mgmt_svc_resp {
	s32 status;
	void *body;
};

static void mgmt_xdr_enc_null(struct rpc_rqst *req, struct xdr_stream *xdr,
			      const void *data)
{
}

static int mgmt_xdr_dec_null(struct rpc_rqst *req, struct xdr_stream *xdr,
			     void *data)
{
	return 0;
}

static void mgmt_xdr_enc_rpc_call(struct rpc_rqst *req, struct xdr_stream *xdr,
				  const void *data)
{
	const struct mango_mgmt_rpc_call_argp *a = data;

	if (mango_mgmt_xdr_encode_u32(xdr, a->prj_id))
		return;
	if (mango_mgmt_xdr_encode_u32(xdr, a->proj_op))
		return;
	if (a->desc && a->desc->arg_encode && a->args_typed)
		a->desc->arg_encode(xdr, a->args_typed);
}

static int mgmt_xdr_dec_rpc_call(struct rpc_rqst *req, struct xdr_stream *xdr,
				 void *data)
{
	const struct mango_mgmt_rpc_call_resp *r = data;

	if (!r->desc || !r->desc->res_decode || !r->res_typed)
		return -EIO;
	return r->desc->res_decode(xdr, r->res_typed);
}

const struct rpc_procinfo mango_mgmt_fwd_procs[] = {
	[MANGO_MGMT_RPC_NULL] = {
		.p_proc    = MANGO_MGMT_RPC_NULL,
		.p_encode  = mgmt_xdr_enc_null,
		.p_decode  = mgmt_xdr_dec_null,
		.p_arglen  = MGMT_NULL_ARG_SZ,
		.p_replen  = MGMT_NULL_RES_SZ,
		.p_statidx = MANGO_MGMT_RPC_NULL,
		.p_name    = "NULL",
	},
	[MANGO_MGMT_RPC_CALL] = {
		.p_proc    = MANGO_MGMT_RPC_CALL,
		.p_encode  = mgmt_xdr_enc_rpc_call,
		.p_decode  = mgmt_xdr_dec_rpc_call,
		.p_arglen  = 2 + MANGO_MGMT_RPC_MAX_BODY_WORDS,
		.p_replen  = MANGO_MGMT_RPC_MAX_BODY_WORDS,
		.p_statidx = MANGO_MGMT_RPC_CALL,
		.p_name    = "RPC_CALL",
	},
};

const struct rpc_procinfo *mango_mgmt_get_rpc_call_procinfo(void)
{
	return &mango_mgmt_fwd_procs[MANGO_MGMT_RPC_CALL];
}

MANGO_COMPAT_SVC_DECODE_FUNC(null)
{
	MANGO_COMPAT_SVC_DECODE_START(0);
	MANGO_COMPAT_SVC_DECODE_RETURN;
}

MANGO_COMPAT_SVC_ENCODE_FUNC(null)
{
	MANGO_COMPAT_SVC_ENCODE_START(0);
	MANGO_COMPAT_SVC_ENCODE_RETURN;
}

static bool mgmt_svc_dec_rpc_call_impl(struct svc_rqst *rqstp,
				       struct xdr_stream *xdr)
{
	struct mango_mgmt_svc_argp *arg = rqstp->rq_argp;
	struct mango_mgmt_svc_resp *res = rqstp->rq_resp;
	struct mango_mgmt_project *proj;
	const struct mango_mgmt_proc_desc *desc;
	size_t arg_size, res_size;

	arg->body = NULL;
	arg->handler = NULL;
	arg->res_encode = NULL;
	arg->owner = NULL;
	arg->decode_status = rpc_success;
	res->body = NULL;
	res->status = 0;

	if (mango_mgmt_xdr_decode_u32(xdr, &arg->prj_id))
		return false;
	if (mango_mgmt_xdr_decode_u32(xdr, &arg->proj_op))
		return false;

	if (arg->prj_id >= MANGO_MGMT_PRJ_MAX) {
		arg->decode_status = rpc_proc_unavail;
		return true;
	}

	rcu_read_lock();
	proj = rcu_dereference(mango_mgmt_projects[arg->prj_id]);
	if (!proj || arg->proj_op >= proj->n_ops) {
		rcu_read_unlock();
		arg->decode_status = rpc_proc_unavail;
		return true;
	}
	desc = &proj->ops[arg->proj_op];
	if (!desc->handler || !desc->arg_decode) {
		rcu_read_unlock();
		arg->decode_status = rpc_proc_unavail;
		return true;
	}
	if (!try_module_get(proj->owner)) {
		rcu_read_unlock();
		arg->decode_status = rpc_proc_unavail;
		return true;
	}
	arg->owner = proj->owner;
	arg->handler = desc->handler;
	arg->res_encode = desc->res_encode;
	arg->scope = desc->scope;
	arg_size = desc->arg_size;
	res_size = desc->res_size;
	rcu_read_unlock();

	arg->body = kzalloc(arg_size, GFP_KERNEL);
	res->body = kzalloc(res_size, GFP_KERNEL);
	if (!arg->body || !res->body) {
		arg->decode_status = rpc_system_err;
		return true;
	}

	if (desc->arg_decode(xdr, arg->body)) {
		arg->decode_status = rpc_garbage_args;
		return true;
	}

	return true;
}

static bool mgmt_svc_enc_rpc_call_impl(struct svc_rqst *rqstp,
				       struct xdr_stream *xdr)
{
	struct mango_mgmt_svc_argp *arg = rqstp->rq_argp;
	struct mango_mgmt_svc_resp *res = rqstp->rq_resp;

	if (arg->res_encode && res->body)
		return arg->res_encode(xdr, res->body) == 0;

	return mango_mgmt_xdr_encode_s32(xdr, res->status) == 0;
}

static bool mgmt_svc_dec_rpc_call(struct svc_rqst *rqstp,
				  struct xdr_stream *xdr)
{
	return mgmt_svc_dec_rpc_call_impl(rqstp, xdr);
}

static bool mgmt_svc_enc_rpc_call(struct svc_rqst *rqstp,
				  struct xdr_stream *xdr)
{
	return mgmt_svc_enc_rpc_call_impl(rqstp, xdr);
}

static __be32 mgmt_svc_proc_null(struct svc_rqst *rqstp)
{
	return rpc_success;
}

static __be32 mgmt_svc_proc_rpc_call(struct svc_rqst *rqstp)
{
	struct mango_mgmt_svc_argp *arg = rqstp->rq_argp;
	struct mango_mgmt_svc_resp *res = rqstp->rq_resp;
	struct mango_mgmt_device_entry *entry;
	void *priv;
	u32 port;
	int status;

	if (arg->decode_status != rpc_success)
		return arg->decode_status;

	entry = READ_ONCE(mango_mgmt_rpc_server_ctx);
	if (!entry)
		return rpc_proc_unavail;

	rcu_read_lock();

	switch (arg->scope) {
	case MANGO_MGMT_SCOPE_DEVID:
		priv = rcu_dereference(entry->inst_devid[arg->prj_id]);
		break;
	case MANGO_MGMT_SCOPE_PORT:
		port = *(u32 *)arg->body;
		if (port >= MANGO_MGMT_MAX_PORTS) {
			priv = NULL;
			break;
		}
		priv = rcu_dereference(entry->inst_port[arg->prj_id][port]);
		break;
	default:
		priv = NULL;
		break;
	}
	if (!priv) {
		rcu_read_unlock();
		return rpc_proc_unavail;
	}

	status = arg->handler(priv, arg->body, res->body);
	res->status = status;

	rcu_read_unlock();
	return rpc_success;
}

static void mgmt_svc_release_rpc_call(struct svc_rqst *rqstp)
{
	struct mango_mgmt_svc_argp *arg = rqstp->rq_argp;
	struct mango_mgmt_svc_resp *res = rqstp->rq_resp;

	kfree(arg->body);
	kfree(res->body);
	arg->body = NULL;
	res->body = NULL;

	if (arg->owner) {
		module_put(arg->owner);
		arg->owner = NULL;
	}
	arg->handler = NULL;
	arg->res_encode = NULL;
}

static inline bool mgmt_svc_call_encode(struct svc_rqst *rqstp)
{
	const struct svc_procedure *procp = rqstp->rq_procinfo;

	if (!procp->pc_encode)
		return true;
	return procp->pc_encode(rqstp, &rqstp->rq_res_stream);
}

#ifdef MANGO_COMPAT_SVC_DISPATCH_TAKES_STATP
static int mgmt_svc_fwd_dispatch(struct svc_rqst *rqstp, __be32 *statp)
{
	const struct svc_procedure *procp = rqstp->rq_procinfo;

	*statp = procp->pc_func(rqstp);

	if (*statp == rpc_drop_reply)
		return 0;

	if (*statp == rpc_success && !mgmt_svc_call_encode(rqstp))
		*statp = rpc_system_err;
	return 1;
}
#else
static int mgmt_svc_fwd_dispatch(struct svc_rqst *rqstp)
{
	const struct svc_procedure *procp = rqstp->rq_procinfo;
	__be32 local_statp;
	__be32 *statp =
		rqstp->rq_accept_statp ? rqstp->rq_accept_statp : &local_statp;

	if (procp->pc_decode &&
	    !procp->pc_decode(rqstp, &rqstp->rq_arg_stream)) {
		*statp = rpc_garbage_args;
		return 1;
	}

	*statp = procp->pc_func(rqstp);

	if (*statp == rpc_drop_reply)
		return 0;

	if (*statp == rpc_success && !mgmt_svc_call_encode(rqstp))
		*statp = rpc_system_err;
	return 1;
}
#endif

const struct svc_procedure mango_mgmt_fwd_svc_procs[] = {
	[MANGO_MGMT_RPC_NULL] = { .pc_func = mgmt_svc_proc_null,
				  .pc_decode = mgmt_svc_dec_null,
				  .pc_encode = mgmt_svc_enc_null,
				  .pc_argsize = 0,
				  MANGO_COMPAT_SVC_ARGZERO(0).pc_ressize = 0,
				  .pc_xdrressize = 0,
				  MANGO_COMPAT_SVC_NAME("NULL") },
	[MANGO_MGMT_RPC_CALL] = { .pc_func = mgmt_svc_proc_rpc_call,
				  .pc_decode = mgmt_svc_dec_rpc_call,
				  .pc_encode = mgmt_svc_enc_rpc_call,
				  .pc_release = mgmt_svc_release_rpc_call,
				  .pc_argsize =
					  sizeof(struct mango_mgmt_svc_argp),
				  MANGO_COMPAT_SVC_ARGZERO(
					  sizeof(struct mango_mgmt_svc_argp))
					  .pc_ressize =
					  sizeof(struct mango_mgmt_svc_resp),
				  .pc_xdrressize =
					  MANGO_MGMT_RPC_MAX_BODY_WORDS,
				  MANGO_COMPAT_SVC_NAME("RPC_CALL") },
};

static_assert(ARRAY_SIZE(mango_mgmt_fwd_procs) == MANGO_MGMT_RPC_NPROC,
	      "one client entry per proc");
static_assert(ARRAY_SIZE(mango_mgmt_fwd_svc_procs) == MANGO_MGMT_RPC_NPROC,
	      "one server entry per proc");

#ifdef MANGO_COMPAT_SVC_VS_COUNT_IS_LONG
static DEFINE_PER_CPU_ALIGNED(unsigned long,
			      mango_mgmt_fwd_svc_count[MANGO_MGMT_RPC_NPROC]);
#else
static DEFINE_PER_CPU_ALIGNED(unsigned int,
			      mango_mgmt_fwd_svc_count[MANGO_MGMT_RPC_NPROC]);
#endif

const struct svc_version mango_mgmt_fwd_svc_version = {
	.vs_vers = MANGO_MGMT_RPC_VERSION,
	.vs_nproc = MANGO_MGMT_RPC_NPROC,
	.vs_proc = mango_mgmt_fwd_svc_procs,
	.vs_dispatch = mgmt_svc_fwd_dispatch,
	.vs_count = mango_mgmt_fwd_svc_count,
	.vs_xdrsize = MANGO_MGMT_RPC_MAX_BODY_WORDS * 4,
	.vs_hidden = true,
};
