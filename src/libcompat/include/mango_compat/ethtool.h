/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#ifndef _MANGO_COMPAT_ETHTOOL_H_
#define _MANGO_COMPAT_ETHTOOL_H_

#include <linux/ethtool.h>

#ifdef MANGO_COMPAT_GET_RXFH_TAKES_PARAM
#define MANGO_COMPAT_GET_RXFH_PROTO(_name)                                     \
	int _name(struct net_device *dev, struct ethtool_rxfh_param *_p)
#define MANGO_COMPAT_GET_RXFH_LOCALS                                           \
	u32 *indir = _p->indir;                                                \
	u8 *key = _p->key
#define MANGO_COMPAT_GET_RXFH_SET_HFUNC(_v)                                    \
	do {                                                                   \
		_p->hfunc = (_v);                                              \
	} while (0)
#else
#define MANGO_COMPAT_GET_RXFH_PROTO(_name)                                     \
	int _name(struct net_device *dev, u32 *indir, u8 *key, u8 *_hfunc)
#define MANGO_COMPAT_GET_RXFH_LOCALS
#define MANGO_COMPAT_GET_RXFH_SET_HFUNC(_v)                                    \
	do {                                                                   \
		if (_hfunc)                                                    \
			*_hfunc = (_v);                                        \
	} while (0)
#endif

#ifdef MANGO_COMPAT_FEC_STATS_TAKES_HIST
#define MANGO_COMPAT_GET_FEC_STATS_PROTO(_name)                                \
	void _name(struct net_device *dev, struct ethtool_fec_stats *s,        \
		   struct ethtool_fec_hist *_hist)
#else
#define MANGO_COMPAT_GET_FEC_STATS_PROTO(_name)                                \
	void _name(struct net_device *dev, struct ethtool_fec_stats *s)
#endif

#endif
