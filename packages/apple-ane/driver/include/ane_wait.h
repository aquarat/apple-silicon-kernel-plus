/* SPDX-License-Identifier: GPL-2.0-only OR MIT */
/*
 * When to look for a job's completion (see ane_tm_wait in src/ane_tm.c).
 *
 * The engine takes very nearly the same time for every run of a program, so
 * the driver remembers how long a program took and sleeps through most of
 * the next run. Only arithmetic lives here: no clock, lock or register, so
 * the same code runs in the host test (tests/apple-ane/).
 *
 * All times are nanoseconds from the push.
 */
#ifndef __ANE_WAIT_H__
#define __ANE_WAIT_H__

#ifdef __KERNEL__
#include <linux/minmax.h>
#include <linux/string.h>
#include <linux/types.h>
#endif

#define ANE_WAIT_PROGRAMS	16

/* Shorter jobs gain nothing from a planned sleep. */
#define ANE_WAIT_SHORT_NS	100000ull
/* Start looking at least this long before the expected end: timer and idle
 * exit latency, and the spread of a program that has only just been seen. */
#define ANE_WAIT_MARGIN_NS	30000ull
#define ANE_WAIT_POLL_MIN_NS	1000ull

/*
 * What identifies a program to the driver: its buffers, its size and the
 * level the engine runs at. Another program at the same addresses only
 * makes the estimate wrong until it has been corrected.
 */
struct ane_wait_key {
	u32 cmd_iova;
	u32 btsp_iova;
	u32 td_count;
	u32 level;
};

struct ane_wait_est {
	struct ane_wait_key key;
	u32 jobs;	/* 0: slot unused */
	u64 mean_ns;
	u64 dev_ns;	/* smoothed absolute deviation */
	u64 used;	/* sequence of the last use, for replacement */
};

struct ane_wait_table {
	struct ane_wait_est est[ANE_WAIT_PROGRAMS];
	u64 seq;
};

/* The slot for this key: its own, or the least recently used one, emptied. */
static inline struct ane_wait_est *ane_wait_lookup(struct ane_wait_table *t,
						   const struct ane_wait_key *key)
{
	struct ane_wait_est *oldest = &t->est[0];

	t->seq++;
	for (unsigned int i = 0; i < ANE_WAIT_PROGRAMS; i++) {
		struct ane_wait_est *e = &t->est[i];

		if (e->jobs && !memcmp(&e->key, key, sizeof(*key))) {
			e->used = t->seq;
			return e;
		}
		if (e->used < oldest->used)
			oldest = e;
	}
	memset(oldest, 0, sizeof(*oldest));
	oldest->key = *key;
	oldest->used = t->seq;
	return oldest;
}

static inline u64 ane_wait_margin(const struct ane_wait_est *e)
{
	u64 margin = e->mean_ns / 64;

	if (margin < 4 * e->dev_ns)
		margin = 4 * e->dev_ns;
	if (margin < ANE_WAIT_MARGIN_NS)
		margin = ANE_WAIT_MARGIN_NS;
	return margin;
}

/* When to look first; 0 if there is nothing to plan with. */
static inline u64 ane_wait_first(const struct ane_wait_est *e)
{
	u64 margin;

	if (!e->jobs || e->mean_ns < ANE_WAIT_SHORT_NS)
		return 0;
	margin = ane_wait_margin(e);
	return e->mean_ns > margin ? e->mean_ns - margin : 0;
}

/*
 * How long to sleep before the next look. Up to the planned first look in
 * one piece; after it, and for a program not seen yet, in steps that cost
 * little next to the job: 1/256 of a known length, 1/32 of the time spent
 * so far on an unknown one, never more than max_ns.
 */
static inline u64 ane_wait_sleep(const struct ane_wait_est *e, u64 elapsed,
				 u64 max_ns)
{
	u64 first = ane_wait_first(e);
	u64 step;

	if (elapsed < first)
		return max(first - elapsed, ANE_WAIT_POLL_MIN_NS);
	step = e->jobs ? e->mean_ns / 256 : elapsed / 32;
	return clamp(step, ANE_WAIT_POLL_MIN_NS, max_ns);
}

/*
 * How much later than asked the timer may end a sleep of us. Kept small: a
 * range timer is set to its upper end, so a share of a long sleep would make
 * every planned look late.
 */
static inline u64 ane_wait_slack_us(u64 us)
{
	return us < 16 ? us / 8 : 2;
}

/*
 * Account a completed run. actual_ns is the engine's own end of the job if
 * the event timestamp gave one (exact), otherwise when the driver noticed.
 * blind: the job ended during the long sleep, so it may have ended long
 * before the driver looked. Without a timestamp, never learn a longer time
 * from that, and step back until a look finds the job running.
 */
static inline void ane_wait_learn(struct ane_wait_est *e, u64 actual_ns,
				  bool exact, bool blind)
{
	u64 dev, margin;

	if (!e->jobs) {
		e->mean_ns = actual_ns;
		e->dev_ns = actual_ns / 32;
		e->jobs = 1;
		return;
	}
	margin = ane_wait_margin(e);
	if (!exact && blind) {
		actual_ns = min(actual_ns, e->mean_ns);
		actual_ns = actual_ns > margin ? actual_ns - margin : 0;
	}
	dev = actual_ns > e->mean_ns ? actual_ns - e->mean_ns
				     : e->mean_ns - actual_ns;
	if (actual_ns + margin < e->mean_ns) {
		/* Overslept: a late look costs latency, an early one only a
		 * few polls, so take the shorter time at once. */
		e->mean_ns = actual_ns;
		e->dev_ns = actual_ns / 32;
	} else {
		if (actual_ns > e->mean_ns)
			e->mean_ns += dev / 4;
		else
			e->mean_ns -= dev / 4;
		if (dev > e->dev_ns)
			e->dev_ns += (dev - e->dev_ns) / 4;
		else
			e->dev_ns -= (e->dev_ns - dev) / 4;
	}
	if (e->jobs != ~0u)
		e->jobs++;
}

#endif /* __ANE_WAIT_H__ */
