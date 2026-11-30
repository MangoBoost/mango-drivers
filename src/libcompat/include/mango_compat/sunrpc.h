/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_COMPAT_SUNRPC_H_
#define _MANGO_COMPAT_SUNRPC_H_

#include <linux/sunrpc/svc.h>
#include <linux/sunrpc/svcsock.h>
#include <linux/sunrpc/svc_xprt.h>

#include <mango_compat/socket.h>

#ifndef MANGO_COMPAT_HAS_SVC_XPRT_CREATE
#include <linux/file.h>
#include <linux/net.h>
#include <linux/in.h>
#include <linux/fdtable.h>

static inline int svc_xprt_create(struct svc_serv *serv, const char *xprt_name,
				  struct net *net, const int family,
				  const unsigned short port, int flags,
				  const struct cred *cred)
{
	struct socket *sock;
	struct sockaddr_in addr;
	struct file *file;
	char name[25];
	int fd, ret;

	ret = sock_create_kern(net, family, SOCK_STREAM, IPPROTO_TCP, &sock);
	if (ret)
		return ret;

	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons(port);

	ret = kernel_bind(sock, MANGO_COMPAT_SOCKADDR(&addr), sizeof(addr));
	if (ret)
		goto err_sock;

	ret = kernel_listen(sock, 64);
	if (ret)
		goto err_sock;

	file = sock_alloc_file(sock, O_RDWR, NULL);
	if (IS_ERR(file))
		return PTR_ERR(file);

	fd = get_unused_fd_flags(O_CLOEXEC);
	if (fd < 0) {
		fput(file);
		return fd;
	}
	fd_install(fd, file);

#ifdef MANGO_COMPAT_SVC_ADDSOCK_TAKES_NET
	ret = svc_addsock(serv, net, fd, name, sizeof(name), cred);
#else
	ret = svc_addsock(serv, fd, name, sizeof(name), cred);
#endif

	close_fd(fd);

	return ret < 0 ? ret : 0;

err_sock:
	sock_release(sock);
	return ret;
}

#endif

static inline void mango_compat_svc_xprt_destroy_all(struct svc_serv *serv,
						     struct net *net)
{
#if defined(MANGO_COMPAT_HAS_SVC_XPRT_CREATE) &&                               \
	defined(MANGO_COMPAT_SVC_XPRT_DESTROY_ALL_HAS_UNREGISTER)
	svc_xprt_destroy_all(serv, net, true);
#elif defined(MANGO_COMPAT_HAS_SVC_XPRT_CREATE)
	svc_xprt_destroy_all(serv, net);
#else
	svc_shutdown_net(serv, net);
#endif
}

static inline int mango_compat_svc_set_num_threads(struct svc_serv *serv,
						   int nrservs)
{
#ifdef MANGO_COMPAT_SVC_SET_NUM_THREADS_TAKES_INT
	return svc_set_num_threads(serv, 0, nrservs);
#else
	return svc_set_num_threads(serv, NULL, nrservs);
#endif
}

static inline void mango_compat_svc_serv_free(struct svc_serv **servp)
{
	if (!*servp)
		return;
#if defined(MANGO_COMPAT_SVC_DESTROY_TAKES_SVCP)
	svc_destroy(servp);
#elif defined(MANGO_COMPAT_SVC_DESTROY_TAKES_KREF)
	svc_destroy(&(*servp)->sv_refcnt);
	*servp = NULL;
#else
	svc_destroy(*servp);
	*servp = NULL;
#endif
}

static inline void mango_compat_svc_recv_one(struct svc_rqst *rqstp)
{
#ifdef MANGO_COMPAT_SVC_RECV_IS_VOID
	svc_recv(rqstp);
#else
	int err;

#ifdef MANGO_COMPAT_SVC_RECV_TAKES_TIMEOUT
	err = svc_recv(rqstp, 60 * HZ);
#else
	err = svc_recv(rqstp);
#endif
#ifdef MANGO_COMPAT_HAS_SVC_PROCESS
	if (err != -EAGAIN && err != -EINTR)
		svc_process(rqstp);
#else
	(void)err;
#endif
#endif
}

static inline bool mango_compat_svc_thread_should_stop(struct svc_rqst *rqstp)
{
#ifdef MANGO_COMPAT_HAS_SVC_THREAD_SHOULD_STOP
	return svc_thread_should_stop(rqstp);
#else
	(void)rqstp;
	return kthread_should_stop();
#endif
}

static inline void mango_compat_svc_thread_init_ok(struct svc_rqst *rqstp)
{
#ifdef MANGO_COMPAT_HAS_SVC_THREAD_INIT_STATUS
	svc_thread_init_status(rqstp, 0);
#else
	(void)rqstp;
#endif
}

#ifdef MANGO_COMPAT_SVC_CREATE_TAKES_OPS
#define MANGO_COMPAT_SVC_CREATE(prog, bufsz, threadfn)                         \
	({                                                                     \
		static const struct svc_serv_ops _ops = {                      \
			.svo_function = (threadfn),                            \
			.svo_enqueue_xprt = svc_xprt_do_enqueue,               \
			.svo_module = THIS_MODULE,                             \
		};                                                             \
		svc_create((prog), (bufsz), &_ops);                            \
	})
#else
#define MANGO_COMPAT_SVC_CREATE(prog, bufsz, threadfn)                         \
	svc_create((prog), (bufsz), (threadfn))
#endif

#define MANGO_COMPAT_SVC_DECODE_FUNC(name)                                     \
	static bool mgmt_svc_dec_##name(struct svc_rqst *rqstp,                \
					struct xdr_stream *xdr)

#define MANGO_COMPAT_SVC_ENCODE_FUNC(name)                                     \
	static bool mgmt_svc_enc_##name(struct svc_rqst *rqstp,                \
					struct xdr_stream *xdr)

#define MANGO_COMPAT_SVC_DECODE_START(nwords)                                  \
	__be32 *p __maybe_unused =                                             \
		(nwords) ? xdr_inline_decode(xdr, (nwords)*4) : NULL;          \
	if ((nwords) && !p)                                                    \
	return false

#define MANGO_COMPAT_SVC_ENCODE_START(nwords)                                  \
	__be32 *p __maybe_unused =                                             \
		(nwords) ? xdr_reserve_space(xdr, (nwords)*4) : NULL;          \
	if ((nwords) && !p)                                                    \
	return false

#define MANGO_COMPAT_SVC_DECODE_RETURN return true
#define MANGO_COMPAT_SVC_ENCODE_RETURN return true

#ifdef MANGO_COMPAT_SVC_PROC_HAS_ARGZERO
#define MANGO_COMPAT_SVC_ARGZERO(sz) .pc_argzero = sz,
#else
#define MANGO_COMPAT_SVC_ARGZERO(sz)
#endif

#ifdef MANGO_COMPAT_SVC_PROC_HAS_NAME
#define MANGO_COMPAT_SVC_NAME(n) .pc_name = n,
#else
#define MANGO_COMPAT_SVC_NAME(n)
#endif

#endif
