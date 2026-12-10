// SPDX-License-Identifier: GPL-2.0-only OR MIT
/* Performance level for the H13 engine (T6000 and T6001). */

#ifndef __ANE_PERF_H__
#define __ANE_PERF_H__

#include <linux/types.h>
#include <linux/workqueue.h>

struct ane_device;
struct ane_perf_soc;
struct device;

/* Busy time is counted in this many equal parts of the window. */
#define ANE_PERF_BUCKETS	10

struct ane_perf {
	/* Resources; NULL if neither the tree nor the fixup provides them. */
	const struct ane_perf_soc *soc;
	void __iomem *dvfs;
	struct device *pd;		/* device in the "perf" (report) domain */
	bool pd_own;			/* pd is ours (fixup), not genpd's */
	bool fixup;			/* resources from the firmware-tree fixup */
	struct device *report;		/* PMP dashboard (apple-pmp-report) */
	unsigned int slot;		/* ANE0 DVFS request slot */

	/* Policy, under engine_lock. */
	unsigned int level;		/* requested while busy; 0 = off */
	unsigned int hold_ms;		/* release this long after the last job */
	unsigned int sustain_ms;	/* busy time in the window before raising */
	unsigned int window_ms;
	unsigned int raised;		/* level requested now; 0 = released */
	bool failed;			/* latched until the driver is reloaded */
	bool vote_stale;		/* a withdrawal still has to be written */
	int error;
	const char *error_step;
	unsigned long last_busy;	/* jiffies at the last completion */
	struct delayed_work release_work;
	u64 bucket_ns[ANE_PERF_BUCKETS];
	u64 bucket_epoch;

	/* Statistics, under engine_lock. */
	u64 raises, releases, not_ready, deferred;
	u64 raised_ns, raised_at;
	u32 last_raise_us, max_raise_us;
	u32 last_release_us, max_release_us;
	u32 on_raised, cmd_raised;	/* clock-control readback after a raise */
	u32 on_released, cmd_released;	/* and after a release */
};

void ane_perf_init(struct ane_device *ane);
void ane_perf_fini(struct ane_device *ane);
bool ane_perf_counting(struct ane_device *ane);
void ane_perf_busy(struct ane_device *ane);
void ane_perf_done(struct ane_device *ane, u64 busy_ns);
void ane_perf_idle(struct ane_device *ane, bool stop);

extern const struct attribute_group ane_perf_group;

#endif /* __ANE_PERF_H__ */
