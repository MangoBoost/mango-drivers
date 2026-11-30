// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/device.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/stddef.h>

#include "contract/smi/smi_abi_v2_kernel.h"

#include "smi_tlv.h"
#include "smi_verb.h"

#include "smi_boot_v2.h"
#include "smi_boot.h"
#include "smi_log.h"
#include "smi_pub.h"
#include "smi_transport.h"
#include "smi_transport_backend.h"

#define SMI_BOOT_V2_DESC_OFF (0)

static const struct smi_desc_rule smi_desc_rules[] = {
	[SMI_DESC_SECTION] = { SMI_DESC_SECTION_MIN_BYTES,
			       SMI_DESC_SECTION_KEY_BYTES },
	[SMI_DESC_BUILD] = { SMI_DESC_BUILD_MIN_BYTES,
			     SMI_DESC_ONCE_KEY_BYTES },
	[SMI_DESC_CARVE] = { SMI_DESC_CARVE_MIN_BYTES,
			     SMI_DESC_ONCE_KEY_BYTES },
	[SMI_DESC_MAP] = { SMI_DESC_MAP_MIN_BYTES, SMI_DESC_MAP_KEY_BYTES },
	[SMI_DESC_BOOT] = { SMI_DESC_BOOT_MIN_BYTES, SMI_DESC_ONCE_KEY_BYTES },
	[SMI_DESC_VERB] = { SMI_DESC_VERB_MIN_BYTES, SMI_DESC_VERB_KEY_BYTES },
	[SMI_DESC_LIMITS] = { SMI_DESC_LIMITS_MIN_BYTES,
			      SMI_DESC_ONCE_KEY_BYTES },
	[SMI_DESC_PORT] = { SMI_DESC_PORT_MIN_BYTES, SMI_DESC_PORT_KEY_BYTES },
};

static int smi_desc_read(struct smi_transport *tp, struct smi_desc *desc,
			 uint8_t **recs, int *len)
{
	struct device *dev = smi_transport_dev(tp);
	uint8_t *buf;
	int ret;

	*recs = NULL;
	*len = 0;
	ret = smi_transport_ro_read(tp, SMI_BOOT_V2_DESC_OFF, desc,
				    sizeof(*desc));
	if (ret)
		return ret;

	if (desc->rec_fmt != SMI_DESC_REC_FMT ||
	    desc->rec_off < sizeof(*desc) || desc->desc_len <= desc->rec_off)
		return -ENOENT;

	buf = devm_kzalloc(dev, desc->desc_len - desc->rec_off, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;
	ret = smi_transport_ro_read(tp, desc->rec_off, buf,
				    desc->desc_len - desc->rec_off);
	if (ret) {
		devm_kfree(dev, buf);
		return ret;
	}

	*recs = buf;
	*len = desc->desc_len - desc->rec_off;
	return 0;
}

int smi_boot_v2_index(struct device *dev, const uint8_t *recs, int len,
		      struct smi_desc_chain *out)
{
	const int n = smi_desc_count(recs, len);
	uint32_t i;

	memset(out, 0, sizeof(*out));
	if (n < 0)
		return n;
	out->refs =
		n ? devm_kcalloc(dev, n, sizeof(*out->refs), GFP_KERNEL) : NULL;
	if (n && !out->refs)
		return -ENOMEM;
	out->bytes = recs;
	out->len = len;
	smi_desc_refs(out);
	for (i = 0; i < out->ref_cnt; i++) {
		struct smi_desc_ref *r = &out->refs[i];

		r->taken = (r->type < ARRAY_SIZE(smi_desc_rules)) &&
			   smi_desc_rules[r->type].min_bytes &&
			   smi_desc_takes(out, r, &smi_desc_rules[r->type]);
	}
	return 0;
}

static int smi_desc_one(const struct smi_desc_chain *c, uint16_t type,
			void *body, size_t cap)
{
	uint32_t at = 0;
	const struct smi_desc_ref *r = smi_desc_each(c, type, &at);

	if (!r)
		return -ENOENT;
	smi_desc_copy(body, cap, r->body, r->len);
	return (int)min_t(size_t, cap, r->len);
}

static int smi_desc_row(const struct smi_desc_chain *c, uint16_t kind,
			struct smi_desc_map *out)
{
	const struct smi_desc_ref *r;
	uint32_t at = 0;

	while ((r = smi_desc_each(c, SMI_DESC_MAP, &at))) {
		smi_desc_copy(out, sizeof(*out), r->body, r->len);
		if (out->kind == kind)
			return 0;
	}
	return -ENOENT;
}

static void *smi_desc_array(struct device *dev, const struct smi_desc_chain *c,
			    uint16_t type, const char *what, size_t size,
			    uint32_t *n)
{
	const uint32_t stated = smi_desc_stated(c, type);
	uint32_t at = 0;

	*n = 0;
	while (smi_desc_each(c, type, &at))
		(*n)++;
	if (*n != stated)
		SMI_DEV_WARN(
			dev,
			"descriptor: %u of %u %s records short or keyed twice: not read",
			stated - *n, stated, what);
	return *n ? devm_kcalloc(dev, *n, size, GFP_KERNEL) : NULL;
}

int smi_boot_v2_verbs(struct device *dev, const struct smi_desc_chain *chain,
		      struct smi_layout *out)
{
	const struct smi_desc_ref *ref;
	uint32_t at = 0;
	uint32_t cnt;

	out->verb_cnt = 0;
	out->verbs = smi_desc_array(dev, chain, SMI_DESC_VERB, "verb",
				    sizeof(*out->verbs), &cnt);
	if (cnt && !out->verbs)
		return -ENOMEM;
	while ((out->verb_cnt < cnt) &&
	       (ref = smi_desc_each(chain, SMI_DESC_VERB, &at))) {
		struct smi_verb_entry *entry = &out->verbs[out->verb_cnt++];

		smi_desc_copy(&entry->rec, sizeof(entry->rec), ref->body,
			      ref->len);
		entry->ref = ref;
	}
	return 0;
}

int smi_boot_v2_ports(struct device *dev, const struct smi_desc_chain *c,
		      struct smi_layout *out)
{
	const struct smi_desc_ref *r;
	uint32_t at = 0, fits = 0;
	uint32_t cnt;

	out->port_cnt = 0;
	out->ports = smi_desc_array(dev, c, SMI_DESC_PORT, "port",
				    sizeof(*out->ports), &cnt);
	if (cnt && !out->ports)
		return -ENOMEM;
	while ((out->port_cnt < cnt) &&
	       (r = smi_desc_each(c, SMI_DESC_PORT, &at))) {
		smi_desc_copy(&out->ports[out->port_cnt++], sizeof(*out->ports),
			      r->body, r->len);
		fits += r->len <= SMI_PUB_FILE_MAX_BYTES;
	}
	out->ports_whole = fits == smi_desc_stated(c, SMI_DESC_PORT);
	return 0;
}

static int smi_boot_v2_log_view(struct smi_transport *tp,
				const struct smi_layout *layout,
				struct smi_log_view *out)
{
	const struct smi_span *region =
		smi_pub_find(&layout->pub, SMI_SECTION_LOG, 0);
	struct smi_pub_log head = { 0 };
	int ret;

	if (!region)
		return -ENOENT;
	if (region->len < sizeof(head))
		return -EPROTO;

	ret = smi_transport_ro_read(tp, region->start, &head, sizeof(head));
	if (ret)
		return ret;
	ret = smi_pub_log_ok(&head, region->len);
	if (ret)
		return ret;

	out->rec_bytes = head.arr.stride;
	out->rec_cnt = head.arr.cnt;
	out->rec_base = region->start + head.arr.prefix.hdr_len;
	out->idx_off = region->start + offsetof(struct smi_pub_log, write_cnt);
	out->head_off = region->start;
	out->span = region->len;
	out->counted = true;
	out->in_ro = true;
	return 0;
}

int smi_boot_v2_pub(struct device *dev, const struct smi_desc_chain *c,
		    struct smi_pub_layout *out)
{
	struct smi_desc_boot boot = { 0 };
	struct smi_desc_map shared = { 0 };
	const struct smi_desc_ref *rec;
	struct smi_desc_section r;
	uint32_t at = 0;
	uint32_t cnt;

	memset(out, 0, sizeof(*out));
	(void)smi_desc_one(c, SMI_DESC_BOOT, &boot, sizeof(boot));
	out->boot = boot.boot;
	out->boot_reason = boot.reason;

	if (smi_desc_row(c, SMI_DESC_MAP_SHARED, &shared)) {
		if (c->len)
			SMI_DEV_WARN(
				dev,
				"descriptor states no shared region: published sections not read");
		return 0;
	}

	out->region = smi_desc_array(dev, c, SMI_DESC_SECTION, "region",
				     sizeof(*out->region), &cnt);
	if (cnt && !out->region)
		return -ENOMEM;
	while ((out->region_cnt < cnt) &&
	       (rec = smi_desc_each(c, SMI_DESC_SECTION, &at))) {
		smi_desc_copy(&r, sizeof(r), rec->body, rec->len);
		if ((r.len < sizeof(struct smi_pub_prefix)) ||
		    !IS_ALIGNED(r.off + offsetof(struct smi_pub_prefix, seq),
				sizeof(u32)) ||
		    !smi_span_in(shared.len, r.off, r.len)) {
			SMI_DEV_WARN(
				dev,
				"region 0x%x/%u of %u B at +%u is no aligned section of the %u B shared region: not read",
				r.kind, r.inst, r.len, r.off, shared.len);
			continue;
		}
		out->region[out->region_cnt++] = (struct smi_pub_region){
			.kind = r.kind,
			.inst = r.inst,
			.span = { .start = r.off, .len = r.len },
		};
	}
	return 0;
}

static bool smi_boot_v2_verb_ok(const struct smi_desc_verb *verb,
				uint32_t usable, uint32_t align)
{
	return round_up(smi_verb_need(verb), (u64)align) <= usable;
}

static void smi_boot_v2_verbs_fit(struct device *dev, struct smi_layout *out,
				  uint32_t usable)
{
	const uint32_t align = 1u << out->limits.slice_shift;
	uint32_t idx, kept = 0;

	for (idx = 0; idx < out->verb_cnt; idx++) {
		const struct smi_verb_entry *entry = &out->verbs[idx];

		if (!smi_boot_v2_verb_ok(&entry->rec, usable, align)) {
			SMI_DEV_WARN(
				dev,
				"verb 0x%04x: needs %llu B, more than a %u B lane: not served",
				entry->rec.opcode, smi_verb_need(&entry->rec),
				usable);
			continue;
		}
		out->verbs[kept++] = *entry;
	}
	out->verb_cnt = kept;
}

static int smi_boot_v2_take(struct device *dev, const struct smi_desc_chain *c,
			    struct smi_layout *out)
{
	struct smi_desc_build build = { 0 };
	int n = smi_desc_one(c, SMI_DESC_BUILD, &build, sizeof(build));
	int ret;

	out->build_valid = n >= (int)sizeof(build.ver);
	if (out->build_valid)
		out->build = build.ver;
	if (n >= (int)sizeof(build))
		strscpy(out->build_tag, build.tag, sizeof(out->build_tag));

	ret = smi_desc_one(c, SMI_DESC_LIMITS, &out->limits,
			   sizeof(out->limits));
	if ((ret >= 0) && (out->limits.slice_shift >= 32))
		ret = -EPROTO;
	if (ret < 0) {
		SMI_DEV_DBG(dev, "descriptor states no Limits this host reads");
		return ret;
	}

	ret = smi_boot_v2_pub(dev, c, &out->pub);
	if (!ret)
		ret = smi_boot_v2_verbs(dev, c, out);
	if (!ret)
		ret = smi_boot_v2_ports(dev, c, out);
	return ret;
}

static void smi_boot_v2_put(struct device *dev, struct smi_layout *l)
{
	if (l->desc.bytes)
		devm_kfree(dev, l->desc.bytes);
	if (l->desc.refs)
		devm_kfree(dev, l->desc.refs);
	if (l->pub.region)
		devm_kfree(dev, l->pub.region);
	if (l->verbs)
		devm_kfree(dev, l->verbs);
	if (l->ports)
		devm_kfree(dev, l->ports);
	memset(l, 0, sizeof(*l));
}

static int smi_boot_v2_lane(struct smi_transport *tp,
			    const struct smi_desc_chain *c,
			    struct smi_layout *out,
			    struct gcq_partition_layout *out_gcq_layout)
{
	struct device *dev = smi_transport_dev(tp);
	const uint16_t want = (FW_IF_TYPE_RPMSG == smi_transport_type(tp))
				      ? SMI_DESC_MAP_LANE_APU
				      : SMI_DESC_MAP_LANE_HOST;
	struct smi_desc_carve carve = { 0 };
	struct smi_desc_map row = { 0 };
	uint32_t room, usable;
	bool mapped_lane;
	uint64_t pa = 0;

	if (smi_desc_row(c, want, &row)) {
		SMI_DEV_DBG(
			dev,
			"no map row for this host: the card named no region it serves");
		return -ENOENT;
	}

	mapped_lane = smi_transport_region_pa(tp, &pa);
	if (mapped_lane &&
	    (smi_desc_one(c, SMI_DESC_CARVE, &carve, sizeof(carve)) > 0) &&
	    ((carve.base_pa + row.off) != pa)) {
		SMI_DEV_DBG(
			dev,
			"the card puts this region at 0x%llx, this host mapped 0x%llx",
			(unsigned long long)(carve.base_pa + row.off),
			(unsigned long long)pa);
		return -EPROTO;
	}

	out->lane_off = mapped_lane ? 0u : row.off;
	room = min(row.len, smi_lane_room(tp->payload_len, out->lane_off));
	if ((row.lane.data_off > room) ||
	    !smi_span_in(room, row.lane.ring_off, row.lane.ring_len)) {
		SMI_DEV_DBG(
			dev,
			"map row puts a %u B ring at +%u and data at +%u of a %u B lane",
			row.lane.ring_len, row.lane.ring_off, row.lane.data_off,
			room);
		return -EPROTO;
	}
	usable = min(row.lane.data_len, room - row.lane.data_off);

	SMI_DEV_VDBG(dev, "Ring Buffer  : Offset 0x%x, Length 0x%x",
		     row.lane.ring_off, row.lane.ring_len);
	SMI_DEV_VDBG(dev, "Data Buffer  : Offset 0x%x, Length 0x%x",
		     row.lane.data_off, usable);

	out->data.start = row.lane.data_off;
	out->data.len = usable;
	smi_boot_v2_verbs_fit(dev, out, usable);

	out_gcq_layout->ring_off = row.lane.ring_off;
	out_gcq_layout->ring_len = row.lane.ring_len;
	out_gcq_layout->sq_slot_bytes = row.lane.sq_slot_bytes;
	out_gcq_layout->cq_slot_bytes = row.lane.cq_slot_bytes;
	return 0;
}

static int smi_boot_v2_probe(struct smi_transport *tp, struct smi_layout *out,
			     struct gcq_partition_layout *out_gcq_layout)
{
	struct device *dev = smi_transport_dev(tp);
	struct smi_desc desc = { 0 };
	uint8_t *recs;
	int ret, len;

	ret = smi_desc_read(tp, &desc, &recs, &len);
	if (ret == -ENOENT)
		SMI_DEV_DBG(
			dev,
			"descriptor encoding %u, records at 0x%x of 0x%x: unreadable",
			desc.rec_fmt, desc.rec_off, desc.desc_len);
	if (ret)
		return ret;

	SMI_DEV_VDBG(dev, "SMID records %u at 0x%x of 0x%x, generations 0x%x",
		     desc.rec_fmt, desc.rec_off, desc.desc_len, desc.gens);
	out->gens = desc.gens;

	ret = smi_boot_v2_index(dev, recs, len, &out->desc);
	if (ret == -EPROTO)
		SMI_DEV_DBG(
			dev,
			"descriptor's records run past its end: unreadable");
	if (ret) {
		devm_kfree(dev, recs);
		return ret;
	}
	ret = smi_boot_v2_take(dev, &out->desc, out);
	if (!ret)
		ret = smi_boot_v2_lane(tp, &out->desc, out, out_gcq_layout);
	if (ret)
		smi_boot_v2_put(dev, out);
	return ret;
}

static bool smi_boot_v2_serving(struct smi_transport *tp,
				const struct smi_layout *l)
{
	struct smi_pub_card st;
	int ret;

	if (!l)
		return true;

	ret = smi_pub_card_head(tp, &l->pub, &st, SMI_PUB_CARD_POLL_BYTES);
	if (ret == -ENODATA)
		return false;

	return ret || (0 != st.tick);
}

static size_t smi_boot_v2_user_copy(const struct smi_transport *tp,
				    uint8_t *out)
{
	size_t len = 0;
	uint32_t idx;

	for (idx = 0; idx < tp->layout.verb_cnt; idx++) {
		const struct smi_verb_entry *entry = &tp->layout.verbs[idx];
		const size_t whole =
			sizeof(struct smi_tlv_hdr) + entry->ref->len;

		if (!smi_verb_for_user(&entry->rec))
			continue;
		memcpy(out + len, entry->ref->body - sizeof(struct smi_tlv_hdr),
		       whole);
		len += whole;
	}
	return len;
}

static int smi_boot_v2_user_verbs(struct smi_transport *tp, uint8_t **out,
				  size_t *len)
{
	uint8_t *buf = kmalloc(tp->layout.desc.len, GFP_KERNEL);

	if (!buf)
		return -ENOMEM;
	*len = smi_boot_v2_user_copy(tp, buf);
	*out = buf;
	return 0;
}

static int smi_boot_v2_rpmsg_attach(struct smi_transport *tp)
{
	struct gcq_partition_layout gcq_layout = { 0 };
	struct smi_log_view log_view = { 0 };
	struct smi_layout layout = { 0 };
	int ret;

	if (!READ_ONCE(tp->ro_base)) {
		TP_ERR(tp,
		       "no shared region mapped: the descriptor is unreadable");
		return -ENODEV;
	}
	ret = smi_boot_probe(tp, &smi_boot_dialect_v2, &layout, &gcq_layout,
			     &log_view);
	if (ret)
		return ret;
	smi_transport_take_layout(tp, &layout);
	return smi_transport_take_log_view(tp, &log_view);
}

const struct smi_boot_dialect smi_boot_dialect_v2 = {
	.magic = SMI_MAGIC_SMID,
	.shared_magic = true,
	.name = "SMID",
	.rpmsg_name = SMI_RPMSG_EPT_NAME_SMID,
	.rpmsg_attach = smi_boot_v2_rpmsg_attach,
	.probe = smi_boot_v2_probe,
	.serving = smi_boot_v2_serving,
	.log_view = smi_boot_v2_log_view,
	.user_verbs = smi_boot_v2_user_verbs,
};
