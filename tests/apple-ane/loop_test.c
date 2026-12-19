// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * Runs the driver's own wait loop (cut out of ane_tm.c into loop.inc by
 * run.sh) on a simulated engine and clock.
 */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint32_t u32;
typedef uint64_t u64;
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define clamp(v, lo, hi) min(max(v, lo), hi)
#include "ane_wait.h"

#define NSEC_PER_USEC 1000ull
#define READ_ONCE(x) (x)
#define div_u64(a, b) ((a) / (b))

struct ane_wait {
	struct ane_wait_table table;
	u64 looks, sleeps;
};
struct ane_device { struct ane_wait wait; };
struct ane_request { int unused; };

static struct { unsigned int in_iowait; } task, *current = &task;
static unsigned int tm_poll_max_us = 50;
static struct ane_device ane;

static u64 now, job_start, job_end;
static u64 split;		/* line 0 ends this much before line 1 */
static u64 eio_at;		/* looks fail from here on; 0 = never */
static u64 slept_to;		/* end of the last sleep */

static u64 ktime_get_ns(void) { return now; }
static u64 rnd(u64 n) { return n ? (u64)rand() % n : 0; }

static void usleep_range(u64 lo, u64 hi)
{
	assert(lo && hi >= lo && hi <= lo + 2 && task.in_iowait);
	now += hi * 1000 + rnd(15000);	/* ends at the upper bound or later */
	slept_to = now;
}

static int ane_tm_collect_events(struct ane_device *a, struct ane_request *req, u32 *finished)
{
	u64 ran = now - job_start;

	(void)a;
	(void)req;
	if (eio_at && ran >= eio_at)
		return -EIO;
	if (ran + split >= job_end)
		*finished |= 1;
	if (ran >= job_end)
		*finished |= 2;
	now += 800;	/* register reads */
	return *finished == 3;
}

#include "loop.inc"

static u64 late_max;

static int run(u64 length, u64 timeout, bool exact)
{
	struct ane_wait_key key = { 1, 1, 1, 0 };
	struct ane_wait_est *e = ane_wait_lookup(&ane.wait.table, &key);
	u32 finished = 0;
	bool blind;
	int status;

	now += 1000000;
	job_start = now;
	job_end = length;
	status = ane_tm_wait(&ane, NULL, e, job_start, timeout, &blind, &finished);
	assert(!task.in_iowait);
	if (status == 1) {
		assert(now - job_start >= length && finished == 3);
		/* blind: only if the job had ended when the last sleep did */
		assert(!blind || slept_to - job_start >= length);
		late_max = max(late_max, now - job_start - length);
		ane_wait_learn(e, exact ? length : now - job_start, exact, blind);
	} else if (status == -ETIMEDOUT) {
		assert(finished != 3 && now - job_start >= timeout);
		assert(now - job_start < timeout + 100000);
	} else {
		assert(status == -EIO && eio_at);
	}
	return status;
}

static void series(const char *name, u64 length, bool exact)
{
	const u64 second = 1000000000;
	u64 sleeps;

	memset(&ane, 0, sizeof(ane));
	for (int i = 0; i < 40; i++)	/* learn */
		assert(run(length + rnd(6000), second, exact) == 1);
	late_max = 0;
	sleeps = ane.wait.sleeps;
	for (int i = 0; i < 500; i++)
		assert(run(length + rnd(6000), second, exact) == 1);
	printf("%-24s late max %6.1f us, %5.1f sleeps per job\n", name, late_max / 1e3,
	       (ane.wait.sleeps - sleeps) / 500.);
	assert(late_max < 100000);
	/* A job that never ends, and a deadline inside the planned sleep. */
	assert(run(5 * second, second, exact) == -ETIMEDOUT);
	assert(run(length, length / 2, exact) == -ETIMEDOUT);
}

int main(void)
{
	const u64 ms = 1000000;

	srand(1);
	series("16 ms", 16 * ms, true);
	series("16 ms, no timestamp", 16 * ms, false);
	series("45 us", 45000, true);

	/* Every length near the points where looks and the end collide, the two
	 * lines ending apart, failing looks, and programs not seen before. */
	for (int i = 0; i < 4; i++) {
		bool exact = i & 1;

		split = i & 2 ? 5000 : 0;
		memset(&ane, 0, sizeof(ane));
		for (u64 length = 20000; length < 3 * ms; length += 331)
			assert(run(length, 1000 * ms, exact) == 1);
		for (eio_at = 20000; eio_at < 3 * ms; eio_at += 3001)
			assert(run(2 * ms, 1000 * ms, exact) != -ETIMEDOUT);
		eio_at = 0;
		for (int n = 0; n < 4000; n++) {
			memset(&ane, 0, sizeof(ane));
			assert(run(20000 + rnd(3 * ms), 1000 * ms, exact) == 1);
		}
	}
	puts("ok");
	return 0;
}
