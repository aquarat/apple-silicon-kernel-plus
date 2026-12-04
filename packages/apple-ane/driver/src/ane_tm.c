// SPDX-License-Identifier: GPL-2.0-only OR MIT
/* Copyright 2022 Eileen Yoon */

#include <linux/device.h>
#include <linux/iopoll.h>
#include <linux/regmap.h>
#include <linux/module.h>
#include "ane_tm.h"

#define ANE_TM_TIMEOUT_MIN_MS 100
#define ANE_TM_TIMEOUT_MAX_MS 10000
static unsigned int tm_timeout_ms = 1000;

static int ane_tm_timeout_set(const char *val, const struct kernel_param *kp)
{
	unsigned int timeout_ms;
	int err;

	err = kstrtouint(val, 0, &timeout_ms);
	if (err)
		return err;
	if (timeout_ms < ANE_TM_TIMEOUT_MIN_MS || timeout_ms > ANE_TM_TIMEOUT_MAX_MS)
		return -EINVAL;
	WRITE_ONCE(*(unsigned int *)kp->arg, timeout_ms);
	return 0;
}

static const struct kernel_param_ops ane_tm_timeout_ops = {
	.set = ane_tm_timeout_set,
	.get = param_get_uint,
};

module_param_cb(tm_timeout_ms, &ane_tm_timeout_ops, &tm_timeout_ms, 0644);
MODULE_PARM_DESC(tm_timeout_ms, "M1 task completion timeout in ms (100-10000, default 1000)");

#define ANE_TQ_COUNT 8
static const int TQ_PRTY_TABLE[ANE_TQ_COUNT] = { 0x1, 0x2, 0x3,	 0x4,
						 0x5, 0x6, 0x1e, 0x1f };

#define ANE_TM_BASE		  0x20000
#define ANE_TQ_BASE		  0x21000

#define TM_ADDR			  0x0
#define TM_INFO			  0x4
#define TM_PUSH			  0x8
#define TM_TQ_EN		  0xc

#define TM_IRQ_EVTC(line)	  (0x14 + (line * 0x14))
#define TM_IRQ_INFO(line)	  (0x18 + (line * 0x14))
#define TM_IRQ_UNK1(line)	  (0x1c + (line * 0x14))
#define TM_IRQ_TMST(line)	  (0x20 + (line * 0x14))
#define TM_IRQ_UNK2(line)	  (0x24 + (line * 0x14))

#define TM_COMMITTED		  0x44
#define TM_STATUS		  0x54
#define TM_ERROR1		  0x58
#define TM_ERROR2		  0x5c
#define TM_ERROR3		  0x60
#define TM_IRQ_EN1		  0x68
#define TM_IRQ_ACK		  0x6c
#define TM_IRQ_EN2		  0x70

#define TQ_STATUS(qid)		  (0x000 + (qid * 0x148))
#define TQ_PRTY(qid)		  (0x010 + (qid * 0x148))
#define TQ_VACANT(qid)		  (0x014 + (qid * 0x148))
#define TQ_INFO(qid)		  (0x01c + (qid * 0x148))

#define TQ_BAR1(qid, bdx)	  (0x020 + (qid * 0x148) + (bdx * 0x4))
#define TQ_NID1(qid)		  (0x0a0 + (qid * 0x148))
#define TQ_SIZE2(qid)		  (0x0a4 + (qid * 0x148))
#define TQ_ADDR2(qid)		  (0x0a8 + (qid * 0x148))

#define TQ_BAR2(qid, bdx)	  (0x0ac + (qid * 0x148) + (bdx * 0x4))
#define TQ_NID2(qid)		  (0x12c + (qid * 0x148))
#define TQ_SIZE1(qid)		  (0x130 + (qid * 0x148))
#define TQ_ADDR1(qid)		  (0x134 + (qid * 0x148))

#define TM_IS_IDLE		  0x1
#define TM_IS_FINE		  0x22222222

#define tm_read32(ane, off)	  (readl(ane->engine + ANE_TM_BASE + off))
#define tq_read32(ane, off)	  (readl(ane->engine + ANE_TQ_BASE + off))
#define tm_write32(ane, off, val) (writel(val, ane->engine + ANE_TM_BASE + off))
#define tq_write32(ane, off, val) (writel(val, ane->engine + ANE_TQ_BASE + off))

/* PMGR owns this register file. Read ACTUAL from its regmap; the driver
 * never writes a power gate. These six words are die 0's set0/base/set1..4. */
int ane_tm_enable(struct ane_device *ane)
{
	u32 value;
	int err;

	for (unsigned int i = 0; i < 6; i++) {
		err = regmap_read(ane->pmgr, 0xc000 + 8 * i, &value);
		if (err)
			return err;
		if ((value & 0xf0) != 0xf0)
			return dev_err_probe(ane->dev, -EIO,
					     "ANE power domain %u is not on\n", i);
	}
	tm_write32(ane, TM_TQ_EN, tm_read32(ane, TM_TQ_EN) | 0x1000);
	for (int qid = 0; qid < ANE_TQ_COUNT; qid++)
		tq_write32(ane, TQ_PRTY(qid), TQ_PRTY_TABLE[qid]);
	tm_write32(ane, TM_IRQ_EN1, 0x4000000);
	tm_write32(ane, TM_IRQ_EN2, 0x6);
	return 0;
}

int ane_tm_enqueue(struct ane_device *ane, struct ane_request *req)
{
	int qid = req->qid;

	tq_write32(ane, TQ_STATUS(qid), 0x1);

	for (int bdx = 0; bdx < ANE_TILE_COUNT; bdx++) {
		tq_write32(ane, TQ_BAR1(qid, bdx), req->bar[bdx]);
	}

	tq_write32(ane, TQ_SIZE1(qid), ((req->td_size >> 2) - 1) << 0x10);
	tq_write32(ane, TQ_ADDR1(qid), req->btsp_iova);
	tq_write32(ane, TQ_NID1(qid), (req->nid & 0xff) << 8 | 1);

	return 0;
}

static void ane_tm_push_tq(struct ane_device *ane, struct ane_request *req)
{
	int qid = req->qid;
	tm_write32(ane, TM_ADDR, tq_read32(ane, TQ_ADDR1(qid)));
	tm_write32(ane, TM_INFO, tq_read32(ane, TQ_SIZE1(qid)) | req->td_count);
	tm_write32(ane, TM_PUSH, TQ_PRTY_TABLE[qid] | (qid & 7) << 8); // magic
}

/*
 * Each event line is a notification FIFO that keeps its newest entries; its
 * count saturates at the line's depth (T6001: 64 on line 0, 2048 on line 1).
 * A program may request an event for every task, so a poller descheduled
 * for about a millisecond legitimately finds hundreds queued on line 1, and
 * line 0 silently loses its oldest entries. The terminal event is a job's
 * newest and survives either way. Only a count above the depth is invalid.
 */
static const u32 ane_tm_line_depth[2] = { 64, 2048 };

static int ane_tm_collect_events(struct ane_device *ane,
				 struct ane_request *req, u32 *finished)
{
	for (unsigned int line = 0; line < 2; line++) {
		u32 count = tm_read32(ane, TM_IRQ_EVTC(line));

		if (count > ane_tm_line_depth[line]) {
			ane->last_overflow = (line << 31) | (count & 0x7fffffff);
			return -EIO;
		}
		for (u32 n = 0; n < count; n++) {
			u32 info = tm_read32(ane, TM_IRQ_INFO(line));

			tm_read32(ane, TM_IRQ_UNK1(line));
			ane->last_tmst = tm_read32(ane, TM_IRQ_TMST(line));
			tm_read32(ane, TM_IRQ_UNK2(line));
			ane->last_info = info;
			if (req && info == (0x05000000 | (req->nid << 16) |
					    (req->td_count - 1)))
				*finished |= BIT(line);
		}
	}
	tm_write32(ane, TM_IRQ_ACK, tm_read32(ane, TM_IRQ_ACK) | 2);
	return *finished == 3 && (tm_read32(ane, TM_STATUS) & TM_IS_IDLE);
}

int ane_tm_execute(struct ane_device *ane, struct ane_request *req)
{
	u32 finished = 0;
	const char *why = "timeout";
	int err, status;

	lockdep_assert_held(&ane->engine_lock);
	ane->last_overflow = 0;
	ane->last_info = 0;

	err = ane_tm_collect_events(ane, NULL, &finished);
	if (err < 0) {
		why = "event count before push";
		goto wedge;
	}
	wmb();
	ane_tm_push_tq(ane, req);
	err = read_poll_timeout(ane_tm_collect_events, status, status != 0,
				1, READ_ONCE(tm_timeout_ms) * 1000, false,
				ane, req, &finished);
	if (!err && status < 0) {
		err = status;
		why = "event count above line depth";
	}
	if (err)
		goto wedge;
	status = tq_read32(ane, TQ_NID1(req->qid));
	if (((status >> 8) & 0xff) != req->nid) {
		err = -EIO;
		why = "queue nid mismatch";
		goto wedge;
	}
	tq_write32(ane, TQ_NID1(req->qid), status & ~1U);
	rmb();
	tq_write32(ane, TQ_STATUS(req->qid), 0x0);
	return 0;

wedge:
	/* DMA may still be active. Pin the module and the mappings until a
	 * cold boot; never force-cycle genpd suppliers shared with PMP. */
	if (!atomic_xchg(&ane->wedged, 1))
		__module_get(THIS_MODULE);
	dev_err(ane->dev,
		"ANE completion failed (%d, %s): finished=%x overflow=%#x last_info=%#x tm_status=%#x err=%#x/%#x/%#x evtc=%u/%u nid1=%#x; restart required\n",
		err, why, finished, ane->last_overflow, ane->last_info,
		tm_read32(ane, TM_STATUS), tm_read32(ane, TM_ERROR1),
		tm_read32(ane, TM_ERROR2), tm_read32(ane, TM_ERROR3),
		tm_read32(ane, TM_IRQ_EVTC(0)), tm_read32(ane, TM_IRQ_EVTC(1)),
		tq_read32(ane, TQ_NID1(req->qid)));
	return err;
}
