// SPDX-License-Identifier: GPL-2.0-only OR MIT
/* Copyright 2022 Eileen Yoon */

#include <linux/device.h>
#include <linux/iopoll.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/regmap.h>
#include <linux/sched.h>
#include <linux/sysfs.h>
#include <linux/timex.h>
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

/*
 * How a submit waits for its completion events:
 *   0  poll with a 1 us sleep (every driver before 0.5.14.9)
 *   1  sleep through most of the program's usual time, then poll in steps of
 *      at most tm_poll_max_us
 * Read once per job, so it can be changed at any time. Writing it also
 * forgets what was learned. The engine's interrupt is no alternative: it
 * stays silent when a job ends (docs/apple-ane.md).
 */
enum { ANE_WAIT_POLL, ANE_WAIT_ADAPTIVE, ANE_WAIT_MODES };
static unsigned int tm_wait;
static atomic_t tm_wait_gen = ATOMIC_INIT(0);

static int ane_tm_wait_set(const char *val, const struct kernel_param *kp)
{
	unsigned int mode;
	int err;

	err = kstrtouint(val, 0, &mode);
	if (err)
		return err;
	if (mode >= ANE_WAIT_MODES)
		return -EINVAL;
	WRITE_ONCE(*(unsigned int *)kp->arg, mode);
	atomic_inc(&tm_wait_gen);
	return 0;
}

static const struct kernel_param_ops ane_tm_wait_ops = {
	.set = ane_tm_wait_set,
	.get = param_get_uint,
};

module_param_cb(tm_wait, &ane_tm_wait_ops, &tm_wait, 0644);
MODULE_PARM_DESC(tm_wait, "Wait for completion by 0 = 1 us poll (default), 1 = learned sleep, then coarse poll (counted as I/O wait)");

#define ANE_TM_POLL_MAX_US 1000
static unsigned int tm_poll_max_us = 50;

static int ane_tm_poll_max_set(const char *val, const struct kernel_param *kp)
{
	return param_set_uint_minmax(val, kp, 1, ANE_TM_POLL_MAX_US);
}

static const struct kernel_param_ops ane_tm_poll_max_ops = {
	.set = ane_tm_poll_max_set,
	.get = param_get_uint,
};

module_param_cb(tm_poll_max_us, &ane_tm_poll_max_ops, &tm_poll_max_us, 0644);
MODULE_PARM_DESC(tm_poll_max_us, "Longest step between polls with tm_wait=1, in us (1-1000, default 50)");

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
					    (req->td_count - 1))) {
				*finished |= BIT(line);
				ane->wait.end_tmst = ane->last_tmst;
			}
		}
		ane->wait.events += count;
	}
	tm_write32(ane, TM_IRQ_ACK, tm_read32(ane, TM_IRQ_ACK) | 2);
	return *finished == 3 && (tm_read32(ane, TM_STATUS) & TM_IS_IDLE);
}

static int ane_tm_look(struct ane_device *ane, struct ane_request *req,
		       u32 *finished)
{
	ane->wait.looks++;
	return ane_tm_collect_events(ane, req, finished);
}

/*
 * Sleep as a wait for a device. The time between two jobs is the client's
 * own work on the CPU; without the hint a frequency governor sees a mostly
 * idle task and runs that work at a low clock, which the 1 us poll avoided
 * by never letting the CPU rest. The system's I/O wait and I/O pressure
 * figures include these sleeps.
 */
static void ane_tm_sleep(u64 us)
{
	unsigned int iowait = current->in_iowait;

	current->in_iowait = 1;
	usleep_range(us, us + ane_wait_slack_us(us));
	current->in_iowait = iowait;
}

/*
 * Sleep until the job is worth looking at, look, repeat. Returns what
 * ane_tm_collect_events() returned last, or -ETIMEDOUT. The last look is
 * always made after the deadline, as read_poll_timeout() does. *blind says
 * that the job ended during the long sleep.
 */
static int ane_tm_wait(struct ane_device *ane, struct ane_request *req,
		       struct ane_wait_est *est, u64 start, u64 timeout,
		       bool *blind, u32 *finished)
{
	const u64 max_ns = READ_ONCE(tm_poll_max_us) * (u64)NSEC_PER_USEC;
	u64 elapsed, sleep;
	int status;

	*blind = false;
	for (;;) {
		elapsed = ktime_get_ns() - start;
		status = ane_tm_look(ane, req, finished);
		if (status)
			return status;
		if (elapsed >= timeout)
			return -ETIMEDOUT;

		/* Once a terminal event is here the rest follows at once. */
		*blind = !*finished && elapsed < ane_wait_first(est);
		sleep = *finished ? ANE_WAIT_POLL_MIN_NS
				  : ane_wait_sleep(est, elapsed, max_ns);
		sleep = div_u64(min(sleep, timeout - elapsed), NSEC_PER_USEC) + 1;
		ane->wait.sleeps++;
		ane_tm_sleep(sleep);
	}
}

/* Upper bounds of the tm_wait_state lateness classes, in us. The classes
 * do not overlap: late_us_5_20 counts 5 us up to 20 us. */
static const u32 ane_wait_late_us[ANE_WAIT_LATE_CLASSES - 1] = { 5, 20, 50, 100, 1000 };

/*
 * The event timestamp counts at 24 MHz. If it is the low half of the CPU's
 * own counter, which a job's end lying between push and now confirms, it
 * says when the engine finished. Returns the job's true length, or 0.
 */
static u64 ane_tm_account(struct ane_device *ane, u64 push_cycles, u64 now_cycles)
{
	struct ane_wait *w = &ane->wait;
	u64 ran = now_cycles - push_cycles;
	u32 late = (u32)now_cycles - w->end_tmst;
	unsigned int class = 0;
	u64 late_ns;

	if (late > ran) {
		w->clock_mismatch++;
		return 0;
	}
	late_ns = div_u64((u64)late * 125, 3);
	w->late_ns += late_ns;
	w->late_last_ns = late_ns;
	while (class < ARRAY_SIZE(ane_wait_late_us) &&
	       late_ns >= (u64)ane_wait_late_us[class] * NSEC_PER_USEC)
		class++;
	w->late_class[class]++;
	return div_u64((ran - late) * 125, 3);
}

static const char *const ane_wait_names[ANE_WAIT_MODES] = { "poll", "adaptive" };

ssize_t ane_tm_wait_state_emit(struct ane_device *ane, char *buf)
{
	struct ane_wait *w = &ane->wait;
	unsigned int mode = READ_ONCE(tm_wait);
	unsigned int programs = 0;
	int len;

	lockdep_assert_held(&ane->engine_lock);
	for (unsigned int i = 0; i < ANE_WAIT_PROGRAMS; i++)
		programs += !!w->table.est[i].jobs;
	len = sysfs_emit(buf,
			 "mode %s\njobs %llu\nlooks %llu\nsleeps %llu\nevents %llu\nblind %llu\n"
			 "clock_mismatch %llu\nlate_ns %llu\nlate_last_ns %llu\nprograms %u\n",
			 ane_wait_names[mode], w->jobs, w->looks, w->sleeps, w->events,
			 w->blind, w->clock_mismatch, w->late_ns, w->late_last_ns, programs);
	for (unsigned int i = 0; i < ANE_WAIT_LATE_CLASSES - 1; i++)
		len += sysfs_emit_at(buf, len, "late_us_%u_%u %llu\n",
				     i ? ane_wait_late_us[i - 1] : 0,
				     ane_wait_late_us[i], w->late_class[i]);
	len += sysfs_emit_at(buf, len, "late_us_%u_up %llu\n",
			     ane_wait_late_us[ANE_WAIT_LATE_CLASSES - 2],
			     w->late_class[ANE_WAIT_LATE_CLASSES - 1]);
	return len;
}

int ane_tm_execute(struct ane_device *ane, struct ane_request *req)
{
	const unsigned int mode = READ_ONCE(tm_wait);
	const u64 timeout_us = READ_ONCE(tm_timeout_ms) * 1000ull;
	struct ane_wait *w = &ane->wait;
	struct ane_wait_est *est = NULL;
	bool blind = false;
	u64 start, push_cycles, ran, exact, looks;
	u32 finished = 0;
	const char *why = "timeout";
	int err, status;
	int gen = atomic_read(&tm_wait_gen);

	lockdep_assert_held(&ane->engine_lock);
	ane->last_overflow = 0;
	ane->last_info = 0;
	if (w->gen != gen) {
		w->gen = gen;
		memset(&w->table, 0, sizeof(w->table));
	}
	if (mode != ANE_WAIT_POLL) {
		const struct ane_wait_key key = {
			.cmd_iova = req->bar[0],
			.btsp_iova = req->btsp_iova,
			.td_count = req->td_count,
			.level = ane->perf.raised,
		};

		est = ane_wait_lookup(&w->table, &key);
	}

	err = ane_tm_collect_events(ane, NULL, &finished);
	if (err < 0) {
		why = "event count before push";
		goto wedge;
	}
	wmb();
	push_cycles = get_cycles();
	start = ktime_get_ns();
	ane_tm_push_tq(ane, req);
	looks = w->looks;
	if (mode == ANE_WAIT_POLL) {
		err = read_poll_timeout(ane_tm_look, status, status != 0,
					1, timeout_us, false, ane, req, &finished);
		w->sleeps += w->looks - looks - 1;
	} else {
		status = ane_tm_wait(ane, req, est, start,
				     timeout_us * NSEC_PER_USEC, &blind, &finished);
		err = status == -ETIMEDOUT ? status : 0;
	}
	if (!err && status < 0) {
		err = status;
		why = "event count above line depth";
	}
	if (err)
		goto wedge;
	exact = ane_tm_account(ane, push_cycles, get_cycles());
	ran = ktime_get_ns() - start;
	w->jobs++;
	if (est) {
		w->blind += blind;
		ane_wait_learn(est, exact ?: ran, exact, blind);
	}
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
