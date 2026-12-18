// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * Host test of the completion wait plan (driver/include/ane_wait.h): runs
 * simulated jobs through the loop of ane_tm_wait() and checks wakeups and
 * how late the completion is noticed.
 */
#include <assert.h>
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

#define MAX_NS 50000ull

static u64 rnd(u64 n)
{
	return n ? ((u64)rand() << 16 ^ (u64)rand()) % n : 0;
}

struct run {
	u64 sleeps, late, late_max, overslept, jobs;
};

/* One job of length ns. A range timer is programmed for its upper end, and
 * waking costs up to 20 us more. */
static void job(struct ane_wait_est *e, u64 ns, bool exact, struct run *r)
{
	u64 t = 0, late;
	bool planned = false;

	while (t < ns) {
		u64 s;

		planned = t < ane_wait_first(e);
		s = ane_wait_sleep(e, t, MAX_NS);
		assert(s <= MAX_NS || planned);
		assert(s >= ANE_WAIT_POLL_MIN_NS);
		t += s + 1000 * (1 + ane_wait_slack_us(s / 1000 + 1)) + rnd(20000);
		r->sleeps++;
	}
	late = t - ns;
	r->late += late;
	r->late_max = max(r->late_max, late);
	r->overslept += planned;
	r->jobs++;
	ane_wait_learn(e, exact ? ns : t, exact, planned);
}

static struct run series(const char *name, u64 ns, u64 jitter, int n, bool exact,
			 struct ane_wait_est *e)
{
	struct run r = { 0 };

	for (int i = 0; i < n; i++)
		job(e, ns + rnd(jitter), exact, &r);
	printf("%-34s %7.1f sleeps/job, late mean %5.1f us max %7.1f us, overslept %llu\n", name,
	       (double)r.sleeps / r.jobs, r.late / 1e3 / r.jobs, r.late_max / 1e3,
	       (unsigned long long)r.overslept);
	return r;
}

int main(void)
{
	struct ane_wait_table t = { 0 };
	struct ane_wait_key k = { 1, 2, 3, 0 }, k5 = { 1, 2, 3, 5 };
	struct ane_wait_est *e = ane_wait_lookup(&t, &k);
	struct run r;

	srand(1);
	/* First run of a program: coarse steps from the start. */
	r = series("first 16 ms job", 16000000, 0, 1, true, e);
	assert(r.late_max < 150000);
	series("settling", 16000000, 6000, 20, true, e);
	r = series("16 ms, 6 us jitter", 16000000, 6000, 2000, true, e);
	assert(r.sleeps / r.jobs < 12 && r.late / r.jobs < 50000 && !r.overslept);
	r = series("16 ms, 300 us jitter", 16000000, 300000, 2000, true, e);
	assert(r.sleeps / r.jobs < 40 && r.late / r.jobs < 50000);
	/* The same buffers at another length (a level change the driver does
	 * not see): one late look, then right again. */
	r = series("drops to 6 ms", 6000000, 6000, 1, true, e);
	assert(r.overslept == 1);
	r = series("6 ms after the drop", 6000000, 6000, 500, true, e);
	assert(!r.overslept && r.late / r.jobs < 50000);
	r = series("back to 16 ms", 16000000, 6000, 500, true, e);
	assert(r.late / r.jobs < 60000);
	/* Without a usable timestamp. */
	memset(&t, 0, sizeof(t));
	e = ane_wait_lookup(&t, &k);
	r = series("16 ms, no timestamp", 16000000, 6000, 2000, false, e);
	assert(r.late / r.jobs < 80000);
	r = series("drops to 6 ms, no timestamp", 6000000, 6000, 2000, false, e);
	assert(r.late / r.jobs < 200000);
	/* Short jobs keep a fine step. */
	e = ane_wait_lookup(&t, &k5);
	r = series("45 us", 45000, 3000, 2000, true, e);
	assert(ane_wait_first(e) == 0 && ane_wait_sleep(e, 0, MAX_NS) == ANE_WAIT_POLL_MIN_NS);

	/* Keys are told apart, found again, and the oldest is replaced. */
	assert(ane_wait_lookup(&t, &k) != e && ane_wait_lookup(&t, &k5) == e);
	for (u32 i = 0; i < ANE_WAIT_PROGRAMS - 1; i++) {
		struct ane_wait_key n = { 100 + i, 0, 1, 0 };

		ane_wait_lookup(&t, &n)->jobs = 1;
	}
	assert(ane_wait_lookup(&t, &k5) == e && e->jobs);
	assert(!ane_wait_lookup(&t, &k)->jobs);
	puts("ok");
	return 0;
}
