/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_COMPAT_SOCKET_H_
#define _MANGO_COMPAT_SOCKET_H_

#include <linux/net.h>
#include <linux/tcp.h>
#include <net/sock.h>
#include <net/tcp.h>

#ifdef MANGO_COMPAT_KERNEL_BIND_TAKES_UNSIZED
#define MANGO_COMPAT_SOCKADDR(p) ((struct sockaddr_unsized *)(p))
#else
#define MANGO_COMPAT_SOCKADDR(p) ((struct sockaddr *)(p))
#endif

#endif
