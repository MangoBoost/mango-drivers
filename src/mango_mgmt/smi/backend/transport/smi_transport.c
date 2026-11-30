// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2026, MangoBoost, Inc. All rights reserved.
 */

#include <linux/device.h>
#include <linux/err.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/mutex.h>
#include <linux/sched/signal.h>
#include <linux/slab.h>
#include <linux/wait.h>

#include "smi_pub.h"
#include "smi_transport.h"
#include "smi_transport_backend.h"

FW_IF_CFG *smi_transport_get_fal(struct smi_transport *tp)
{
	if (!tp)
		return NULL;

	return &tp->fw_if_cfg;
}

struct device *smi_transport_dev(struct smi_transport *tp)
{
	return tp ? tp->dev : NULL;
}

int smi_transport_window_read(struct smi_transport *tp, uint32_t off, void *dst,
			      size_t len)
{
	if (!tp || !dst)
		return -EINVAL;
	if (!tp->ops || !tp->ops->window_read)
		return -EOPNOTSUPP;

	return tp->ops->window_read(tp, off, dst, len);
}

FW_IF_TYPE smi_transport_type(struct smi_transport *tp)
{
	return tp ? tp->type : MAX_FW_IF_TYPE;
}

bool smi_transport_region_pa(struct smi_transport *tp, uint64_t *out)
{
	if (!tp || !out || (0u == tp->payload_pa))
		return false;

	*out = tp->payload_pa;
	return true;
}

static const char *smi_pub_kind_word(uint16_t kind)
{
	switch (kind) {
	case SMI_SECTION_CARD:
		return "Status";
	case SMI_SECTION_SENSORS:
		return "Sensors";
	default:
		return "published";
	}
}

static void smi_pub_fit(struct smi_transport *tp, struct smi_span *sec,
			const char *what)
{
	const uint32_t room =
		READ_ONCE(tp->ro_base) ? tp->ro_len : tp->payload_len;

	if (sec->len && !smi_span_in(room, sec->start, sec->len)) {
		dev_warn(
			tp->dev,
			"%s section of %u B at +%u is past the %u B mapping: not read\n",
			what, sec->len, sec->start, room);
		sec->len = 0;
	}
}

void smi_transport_fit_pub(struct smi_transport *tp, struct smi_pub_layout *pub)
{
	uint32_t i;

	for (i = 0; i < pub->region_cnt; i++)
		smi_pub_fit(tp, &pub->region[i].span,
			    smi_pub_kind_word(pub->region[i].kind));
}

void smi_transport_take_layout(struct smi_transport *tp,
			       const struct smi_layout *layout)
{
	uint32_t room;

	if (!tp || !layout)
		return;

	tp->layout = *layout;

	room = smi_lane_room(tp->payload_len, tp->layout.lane_off);
	if (((uint64_t)tp->layout.data.start + tp->layout.data.len) > room) {
		dev_warn(
			tp->dev,
			"window claims %u B at +%u, the lane has %u B: clamping\n",
			tp->layout.data.len, tp->layout.data.start, room);
		tp->layout.data.len = (tp->layout.data.start < room)
					      ? (room - tp->layout.data.start)
					      : 0u;
	}
}

int smi_transport_ro_read(struct smi_transport *tp, uint32_t off, void *dst,
			  size_t len)
{
	const void *ro;

	if (!tp || !dst)
		return -EINVAL;

	ro = READ_ONCE(tp->ro_base);
	if (!ro)
		return smi_transport_window_read(tp, off, dst, len);
	if (!smi_span_in(tp->ro_len, off, len))
		return -ERANGE;

	memcpy(dst, (const uint8_t *)ro + off, len);

	return 0;
}

int smi_transport_ro_read32(struct smi_transport *tp, uint32_t off,
			    uint32_t *out)
{
	const void *ro;

	if (!tp || !out || !IS_ALIGNED(off, sizeof(*out)))
		return -EINVAL;

	ro = READ_ONCE(tp->ro_base);
	if (!ro) {
		if (!tp->ops || !tp->ops->window_read32)
			return -EOPNOTSUPP;
		return tp->ops->window_read32(tp, off, out);
	}
	if (!smi_span_in(tp->ro_len, off, sizeof(*out)))
		return -ERANGE;

	*out = READ_ONCE(*(const uint32_t *)((const uint8_t *)ro + off));

	return 0;
}

int fw_if_err_to_errno(uint32_t err)
{
	switch (err) {
	case FW_IF_ERRORS_NONE:
		return 0;
	case FW_IF_ERRORS_PARAMS:
	case FW_IF_ERRORS_INVALID_HANDLE:
	case FW_IF_ERRORS_INVALID_CFG:
	case FW_IF_ERRORS_UNRECOGNISED_OPTION:
		return -EINVAL;
	case FW_IF_ERRORS_TIMEOUT:
		return -ETIMEDOUT;
	case FW_IF_ERRORS_DRIVER_IN_USE:
		return -EBUSY;
	case FW_IF_ERRORS_DRIVER_NOT_INITIALISED:
		return -ENODEV;
	case FW_IF_ERRORS_DRIVER_RX_MODE:
		return -EOPNOTSUPP;
	case FW_IF_ERRORS_BINDING:
		return -ENOLINK;
	case FW_IF_GCQ_ERRORS_STOPPED:
		return -ECANCELED;
	default:
		return -EIO;
	}
}

static void slot_class_wake(struct smi_slot_class *slot_class)
{
	unsigned long flags;

	spin_lock_irqsave(&slot_class->lock, flags);
	wake_up_all(&slot_class->wq);
	spin_unlock_irqrestore(&slot_class->lock, flags);
}

void smi_transport_set_halted(struct smi_transport *tp, bool halted)
{
	if (!tp)
		return;

	WRITE_ONCE(tp->halted, halted);
	mutex_lock(&tp->cmd_lock);
	mutex_unlock(&tp->cmd_lock);
	if (halted) {
		slot_class_wake(&tp->bulk);
		smi_transport_cid_wake(tp);
	}
}

bool smi_transport_halted(struct smi_transport *tp)
{
	return !tp || READ_ONCE(tp->halted);
}

bool smi_transport_stopping(struct smi_transport *tp)
{
	const bool *stop = tp ? READ_ONCE(tp->stop) : NULL;

	return stop && READ_ONCE(*stop);
}

bool smi_transport_ending(struct smi_transport *tp)
{
	return smi_transport_halted(tp) || smi_transport_stopping(tp);
}

void smi_transport_attached(struct smi_transport *tp)
{
	if (tp)
		WRITE_ONCE(tp->stop, NULL);
}

int smi_transport_submit_begin(struct smi_transport *tp)
{
	if (!tp)
		return -EINVAL;

	mutex_lock(&tp->cmd_lock);
	if (smi_transport_ending(tp)) {
		mutex_unlock(&tp->cmd_lock);
		return -ECANCELED;
	}

	return 0;
}

void smi_transport_submit_end(struct smi_transport *tp)
{
	mutex_unlock(&tp->cmd_lock);
}

static uint32_t smi_log_line_bytes(const struct smi_log_view *view)
{
	return view->counted ? sizeof(struct smi_log_line) : view->rec_bytes;
}

int smi_transport_take_log_view(struct smi_transport *tp,
				const struct smi_log_view *view)
{
	uint64_t span;
	uint32_t room;

	if (!tp || !view)
		return -EINVAL;

	memset(&tp->log_view, 0, sizeof(tp->log_view));
	if (!view->rec_cnt)
		return 0;

	room = (view->in_ro && READ_ONCE(tp->ro_base)) ? tp->ro_len
						       : tp->payload_len;
	span = (uint64_t)view->rec_base +
	       (uint64_t)view->rec_bytes * view->rec_cnt;

	if (!view->rec_bytes ||
	    (smi_log_line_bytes(view) > SMI_LOG_SNAPSHOT_BYTES) ||
	    span > room) {
		TP_ERR(tp, "window states %u x %u B log records at +%u of %u B",
		       view->rec_cnt, view->rec_bytes, view->rec_base, room);
		return -EPROTO;
	}

	tp->log_view = *view;

	return 0;
}

static int smi_log_read(struct smi_transport *tp, uint32_t off, void *dst,
			size_t len)
{
	return tp->log_view.in_ro
		       ? smi_transport_ro_read(tp, off, dst, len)
		       : smi_transport_window_read(tp, off, dst, len);
}

static int smi_log_read32(struct smi_transport *tp, uint32_t off, uint32_t *out)
{
	if (tp->log_view.in_ro)
		return smi_transport_ro_read32(tp, off, out);
	if (!tp->ops || !tp->ops->window_read32)
		return -EOPNOTSUPP;
	return tp->ops->window_read32(tp, off, out);
}

uint32_t smi_transport_log_records(struct smi_transport *tp)
{
	return tp ? tp->log_view.rec_cnt : 0;
}

bool smi_transport_log_counted(struct smi_transport *tp)
{
	return tp && tp->log_view.counted;
}

int smi_transport_log_index(struct smi_transport *tp, uint32_t *out_index)
{
	uint32_t raw = 0;
	int ret;

	if (!tp || !out_index)
		return -EINVAL;
	if (!tp->log_view.rec_cnt)
		return -EOPNOTSUPP;

	ret = smi_log_read32(tp, tp->log_view.idx_off, &raw);
	if (ret)
		return ret;

	*out_index = tp->log_view.counted ? raw : raw % tp->log_view.rec_cnt;

	return 0;
}

int smi_transport_log_head(struct smi_transport *tp)
{
	const struct smi_log_view *view;
	struct smi_pub_log head;
	int ret;

	if (!tp)
		return -EINVAL;
	view = &tp->log_view;
	if (!view->counted)
		return -EOPNOTSUPP;

	ret = smi_log_read(tp, view->head_off, &head, sizeof(head));
	if (ret)
		return ret;
	ret = smi_pub_log_ok(&head, view->span);
	if (ret)
		return ret;
	if ((head.arr.cnt != view->rec_cnt) ||
	    (head.arr.stride != view->rec_bytes) ||
	    (view->head_off + head.arr.prefix.hdr_len != view->rec_base))
		return -ESTALE;
	return 0;
}

int smi_transport_log_read_record(struct smi_transport *tp, uint32_t slot,
				  void *dst, size_t cap)
{
	if (!tp || !dst)
		return -EINVAL;
	if (!tp->log_view.rec_cnt)
		return -EOPNOTSUPP;
	if (slot >= tp->log_view.rec_cnt)
		return -ERANGE;
	if (cap < smi_log_line_bytes(&tp->log_view))
		return -ENOSPC;

	return smi_log_read(
		tp, tp->log_view.rec_base + (slot * tp->log_view.rec_bytes),
		dst, smi_log_line_bytes(&tp->log_view));
}

struct smi_transport *smi_transport_alloc(struct device *dev, FW_IF_TYPE type)
{
	struct smi_transport *tp;

	tp = devm_kzalloc(dev, sizeof(*tp), GFP_KERNEL);
	if (!tp)
		return NULL;

	tp->dev = dev;
	tp->type = type;
	mutex_init(&tp->cmd_lock);
	spin_lock_init(&tp->bulk.lock);
	init_waitqueue_head(&tp->bulk.wq);
	init_waitqueue_head(&tp->cid_wq);
	WRITE_ONCE(tp->halted, true);

	return tp;
}

static const struct smi_transport_backend *const smi_backends[] = {
	&gcq_transport_backend,
	&rpmsg_transport_backend,
};

struct smi_transport *smi_transport_create(struct device *dev, FW_IF_TYPE type,
					   const struct smi_transport_res *res)
{
	const struct smi_transport_backend *be = NULL;
	struct smi_transport *tp;
	size_t i;
	int ret;

	if (!dev)
		return ERR_PTR(-EINVAL);

	for (i = 0; i < ARRAY_SIZE(smi_backends); i++) {
		if (smi_backends[i]->type == type) {
			be = smi_backends[i];
			break;
		}
	}
	if (!be) {
		dev_err(dev, "no transport backend of type %d\n", type);
		return ERR_PTR(-EINVAL);
	}

	tp = smi_transport_alloc(dev, type);
	if (!tp)
		return ERR_PTR(-ENOMEM);
	tp->stop = res ? res->stop : NULL;

	ret = be->create(tp, res);
	if (ret)
		return ERR_PTR(ret);

	ret = smi_transport_slots_init(tp);
	if (ret)
		return ERR_PTR(ret);

	return tp;
}

static struct smi_slot_class *slot_class_of(struct smi_transport *tp,
					    enum smi_region_type type)
{
	if (type == SMI_REGION_DATA)
		return &tp->bulk;

	return NULL;
}

static int slot_class_init(struct smi_transport *tp,
			   struct smi_slot_class *slot_class, uint32_t start,
			   uint32_t len, uint32_t count)
{
	const uint32_t base = ALIGN(start, SMI_SLOT_ALIGN);
	uint32_t room, size;

	BUILD_BUG_ON(SMI_SLOTS_BULK > 32);
	BUILD_BUG_ON(SMI_SLOT_ALIGN & (SMI_SLOT_ALIGN - 1));

	if (base < start || (base - start) >= len)
		return -ENOSPC;

	room = len - (base - start);
	size = ALIGN_DOWN(room / count, SMI_SLOT_ALIGN);
	if (!size)
		return -ENOSPC;

	slot_class->base = base;
	slot_class->size = size;
	slot_class->count = count;
	slot_class->free_map = (count >= 32) ? ~0u : ((1u << count) - 1u);
	slot_class->retired_map = 0;

	dev_dbg(tp->dev, "staging: %u slots of %u bytes at 0x%x\n", count, size,
		base);

	return 0;
}

uint32_t smi_transport_v2_slice_len(const struct smi_transport *tp,
				    const struct smi_desc_verb *verb)
{
	return (uint32_t)round_up(smi_verb_need(verb),
				  1ull << tp->layout.limits.slice_shift);
}

static uint32_t smi_transport_widest(const struct smi_transport *tp)
{
	uint32_t idx, widest = 0;

	for (idx = 0; idx < tp->layout.verb_cnt; idx++)
		widest = max(widest, smi_transport_v2_slice_len(
					     tp, &tp->layout.verbs[idx].rec));
	return widest;
}

static int smi_v2_slots_init(struct smi_transport *tp, uint32_t usable)
{
	const uint32_t stride = smi_transport_widest(tp);

	if (!stride)
		return -EPROTO;
	tp->v2_slots.stride = stride;
	tp->v2_slots.count = usable / stride;
	return 0;
}

int smi_transport_slots_init(struct smi_transport *tp)
{
	uint32_t addr = 0;
	uint32_t len = 0;
	int ret;

	if (!tp)
		return -EINVAL;

	if (tp->layout.gens & SMI_V2_GEN_BIT) {
		ret = smi_v2_slots_init(tp, tp->layout.data.len);
		if (ret)
			TP_ERR(tp, "the card states no verb with a body");
		return ret;
	}

	smi_data_payload(&tp->layout.data, &addr, &len);
	ret = slot_class_init(tp, &tp->bulk, addr, len, SMI_SLOTS_BULK);
	if (ret)
		TP_ERR(tp,
		       "the window's data region cannot hold the staging slots");
	return ret;
}

static int slot_take(struct smi_transport *tp,
		     struct smi_slot_class *slot_class, uint32_t *addr,
		     uint32_t *len, unsigned long timeout, bool uninterruptible)
{
	const unsigned long wait_deadline = jiffies + timeout;
	unsigned long flags, left;
	DEFINE_WAIT(wait);
	bool queued = false;
	bool signalled, ending;
	int bit;

	spin_lock_irqsave(&slot_class->lock, flags);
	for (;;) {
		bit = (queued || !slot_class->waiters)
			      ? ffs((int)slot_class->free_map) - 1
			      : -1;
		if (bit >= 0) {
			slot_class->free_map &= ~(1u << bit);
			if (queued) {
				slot_class->waiters--;
				finish_wait(&slot_class->wq, &wait);
			}
			spin_unlock_irqrestore(&slot_class->lock, flags);
			*addr = slot_class->base +
				((uint32_t)bit * slot_class->size);
			*len = slot_class->size;
			return 0;
		}

		signalled = !uninterruptible && signal_pending(current);
		ending = smi_transport_ending(tp);
		left = smi_wait_left(jiffies, wait_deadline);
		if (ending || (queued && (signalled || !left))) {
			const int ret = ending	    ? -ECANCELED
					: signalled ? -EINTR
						    : -ETIMEDOUT;

			if (!queued) {
				spin_unlock_irqrestore(&slot_class->lock,
						       flags);
				return ret;
			}
			slot_class->waiters--;
			finish_wait(&slot_class->wq, &wait);
			spin_unlock_irqrestore(&slot_class->lock, flags);
			wake_up(&slot_class->wq);
			return ret;
		}

		if (!queued) {
			slot_class->waiters++;
			queued = true;
		}

		prepare_to_wait_exclusive(&slot_class->wq, &wait,
					  uninterruptible ? TASK_UNINTERRUPTIBLE
							  : TASK_INTERRUPTIBLE);
		spin_unlock_irqrestore(&slot_class->lock, flags);
		schedule_timeout(left);
		spin_lock_irqsave(&slot_class->lock, flags);
	}
}

static bool slot_give(struct smi_slot_class *slot_class, uint32_t addr,
		      bool retire)
{
	unsigned long flags;
	uint32_t bit;
	bool retired = false;

	if (!slot_class->size || addr < slot_class->base)
		return false;

	bit = (addr - slot_class->base) / slot_class->size;
	if (bit >= slot_class->count)
		return false;

	spin_lock_irqsave(&slot_class->lock, flags);
	retired = retire && ((hweight32(slot_class->retired_map) + 1u) <
			     slot_class->count);
	if (retired)
		slot_class->retired_map |= (1u << bit);
	else
		slot_class->free_map |= (1u << bit);
	spin_unlock_irqrestore(&slot_class->lock, flags);

	wake_up(&slot_class->wq);

	return retired;
}

int smi_transport_get_region(struct smi_transport *tp,
			     enum smi_region_type type, uint32_t *addr,
			     uint32_t *len, unsigned long timeout,
			     bool uninterruptible)
{
	struct smi_slot_class *slot_class;

	if (!tp || !addr || !len)
		return -EINVAL;

	slot_class = slot_class_of(tp, type);
	if (!slot_class || !slot_class->size)
		return -EINVAL;

	return slot_take(tp, slot_class, addr, len, timeout, uninterruptible);
}

uint32_t smi_transport_v2_slot_cnt(const struct smi_transport *tp)
{
	return tp ? tp->v2_slots.count : 0u;
}

void smi_transport_v2_slot(const struct smi_transport *tp, uint16_t cid,
			   uint32_t *slice_off, uint32_t *addr)
{
	*slice_off = (uint32_t)cid * tp->v2_slots.stride;
	*addr = tp->layout.data.start + *slice_off;
}

wait_queue_head_t *smi_transport_cid_wq(struct smi_transport *tp)
{
	return &tp->cid_wq;
}

void smi_transport_cid_wake(struct smi_transport *tp)
{
	wake_up(&tp->cid_wq);
}

void smi_transport_put_region(struct smi_transport *tp,
			      enum smi_region_type type, uint32_t addr)
{
	struct smi_slot_class *slot_class = tp ? slot_class_of(tp, type) : NULL;

	if (slot_class)
		(void)slot_give(slot_class, addr, false);
}

void smi_transport_retire_region(struct smi_transport *tp,
				 enum smi_region_type type, uint32_t addr)
{
	struct smi_slot_class *slot_class = tp ? slot_class_of(tp, type) : NULL;

	if (!slot_class)
		return;

	if (slot_give(slot_class, addr, true))
		dev_warn(
			tp->dev,
			"staging slot 0x%x retired: no answer came for it (%u retired of %u)\n",
			addr, hweight32(slot_class->retired_map),
			slot_class->count);
	else
		dev_warn(
			tp->dev,
			"staging slot 0x%x reused unanswered: nothing else left in its class\n",
			addr);
}

uint32_t smi_transport_tx_capacity(struct smi_transport *tp)
{
	return tp ? tp->tx_capacity : 0;
}

const char *smi_transport_build_tag(struct smi_transport *tp)
{
	return tp ? tp->layout.build_tag : "";
}

int smi_transport_build(struct smi_transport *tp, struct smi_fw_version *out)
{
	if (!tp || !out)
		return -EINVAL;
	if (!tp->layout.build_valid)
		return -ENOENT;

	*out = tp->layout.build;

	return 0;
}

const struct smi_desc_verb *smi_transport_verb(struct smi_transport *tp,
					       uint16_t opcode)
{
	uint32_t i;

	for (i = 0; tp && (i < tp->layout.verb_cnt); i++)
		if (tp->layout.verbs[i].rec.opcode == opcode)
			return &tp->layout.verbs[i].rec;

	return NULL;
}

bool smi_transport_states_verbs(struct smi_transport *tp)
{
	return tp && tp->layout.verb_cnt;
}

uint32_t smi_transport_verb_longest_ms(struct smi_transport *tp)
{
	uint32_t ms = 0;
	uint32_t i;

	for (i = 0; tp && (i < tp->layout.verb_cnt); i++)
		ms = max(ms, tp->layout.verbs[i].rec.timeout_ms);

	return ms;
}

struct smi_desc_limits smi_transport_limits(struct smi_transport *tp)
{
	return tp ? tp->layout.limits : (struct smi_desc_limits){ 0 };
}

const struct smi_boot_dialect *
smi_transport_dialect(const struct smi_transport *tp)
{
	return tp ? tp->layout.dialect : NULL;
}

uint32_t smi_transport_gens(struct smi_transport *tp)
{
	return tp ? tp->layout.gens : 0u;
}

bool smi_transport_publishes(struct smi_transport *tp)
{
	const struct smi_span *status =
		tp ? smi_pub_find(&tp->layout.pub, SMI_SECTION_CARD, 0) : NULL;

	return status && status->len;
}

const struct smi_desc_port *smi_transport_ports(struct smi_transport *tp,
						uint32_t *cnt)
{
	*cnt = tp ? tp->layout.port_cnt : 0;
	return tp ? tp->layout.ports : NULL;
}

const struct smi_desc_chain *smi_transport_desc(const struct smi_transport *tp)
{
	return tp ? &tp->layout.desc : NULL;
}

bool smi_transport_ports_whole(const struct smi_transport *tp)
{
	return tp && tp->layout.ports_whole;
}

const struct smi_pub_layout *smi_transport_pub(struct smi_transport *tp)
{
	static const struct smi_pub_layout none;

	return tp ? &tp->layout.pub : &none;
}

int smi_transport_read(struct smi_transport *tp, uint32_t offset, void *dst,
		       size_t len)
{
	if (!tp || !tp->ops || !tp->ops->read)
		return -EINVAL;
	return tp->ops->read(tp, offset, dst, len);
}

int smi_transport_write(struct smi_transport *tp, uint32_t offset,
			const void *src, size_t len)
{
	if (!tp || !tp->ops || !tp->ops->write)
		return -EINVAL;
	return tp->ops->write(tp, offset, src, len);
}

static void slot_class_reclaim(struct smi_slot_class *slot_class)
{
	unsigned long flags;

	spin_lock_irqsave(&slot_class->lock, flags);
	slot_class->free_map |= slot_class->retired_map;
	slot_class->retired_map = 0;
	spin_unlock_irqrestore(&slot_class->lock, flags);

	wake_up(&slot_class->wq);
}

int smi_transport_start(struct smi_transport *tp)
{
	if (!tp)
		return -EINVAL;

	slot_class_reclaim(&tp->bulk);

	if (!tp->ops || !tp->ops->start)
		return 0;
	return tp->ops->start(tp);
}

void smi_transport_stop(struct smi_transport *tp)
{
	if (tp && tp->ops && tp->ops->stop)
		tp->ops->stop(tp);
}

int smi_transport_check_compatibility(struct smi_transport *tp, uint16_t major,
				      uint16_t minor)
{
	if (!tp || !tp->ops || !tp->ops->check_compatibility)
		return -ENOTSUPP;
	return tp->ops->check_compatibility(tp, major, minor);
}

void smi_transport_invalidate_io(struct smi_transport *tp)
{
	if (!tp)
		return;

	WRITE_ONCE(tp->base_virt_addr, NULL);
	WRITE_ONCE(tp->payload_base_virt_addr, NULL);
	WRITE_ONCE(tp->ro_base, NULL);
}
