// SPDX-License-Identifier: GPL-2.0-only OR MIT
/* Busy-queue performance level for the T6001 H13 engine. */

#ifndef __ANE_PERF_H__
#define __ANE_PERF_H__

#include <linux/types.h>
#include <linux/workqueue.h>

struct ane_device;
struct device;

struct ane_perf {
	/* Resources, from the device tree; NULL if not described. */
	void __iomem *dvfs;
	struct device *pd;		/* virtual device of the "perf" domain */
	struct device *report;		/* PMP dashboard (apple-pmp-report) */
	unsigned int slot;		/* ANE0 DVFS request slot */

	/* Policy, under engine_lock. */
	unsigned int level;		/* requested while busy; 0 = off */
	unsigned int hold_ms;		/* release this long after the last job */
	unsigned int raised;		/* level requested now; 0 = released */
	bool failed;			/* latched until the driver is reloaded */
	bool vote_stale;		/* a withdrawal still has to be written */
	int error;
	const char *error_step;
	unsigned long last_busy;	/* jiffies at the last completion */
	struct delayed_work release_work;

	/* Statistics, under engine_lock. */
	u64 raises, releases, not_ready;
	u64 raised_ns, raised_at;
	u32 last_raise_us, max_raise_us;
	u32 last_release_us, max_release_us;
	u32 on_raised, cmd_raised;	/* clock-control readback after a raise */
	u32 on_released, cmd_released;	/* and after a release */
};

void ane_perf_init(struct ane_device *ane);
void ane_perf_fini(struct ane_device *ane);
void ane_perf_busy(struct ane_device *ane);
void ane_perf_done(struct ane_device *ane);
void ane_perf_idle(struct ane_device *ane, bool stop);

extern const struct attribute_group ane_perf_group;

#endif /* __ANE_PERF_H__ */
