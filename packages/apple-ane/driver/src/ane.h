// SPDX-License-Identifier: GPL-2.0-only OR MIT
/* Copyright 2022 Eileen Yoon */

#ifndef __ANE_H__
#define __ANE_H__

#include <linux/atomic.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/pm_qos.h>
#include <linux/seqlock.h>
#include <linux/sysfs.h>
#include <linux/workqueue.h>

#include <drm/drm_device.h>
#include <drm/drm_mm.h>

#include "ane_stats.h"
#include "ane_wait.h"
#include "ane_perf.h"

/* Quoted so this tree's copy wins over any stray one in the kernel
 * headers; the kernel include path is searched before ccflags. */
#include "uapi/drm/ane_accel.h"

struct device_node;

#define ANE_WAIT_LATE_CLASSES 6

/* Completion wait (ane_tm.c), under engine_lock. */
struct ane_wait {
	struct ane_wait_table table;
	int gen;			/* tm_wait write last acted on */
	u32 end_tmst;			/* timestamp of the last terminal event */

	/* Statistics since probe, over every mode: compare readings. */
	u64 jobs, looks, sleeps, events;
	u64 blind;			/* ended during the long sleep */
	u64 clock_mismatch;
	u64 late_ns, late_last_ns;	/* from the engine's end to noticing it */
	u64 late_class[ANE_WAIT_LATE_CLASSES];
};

struct ane_device {
	struct drm_device drm;
	struct device *dev;

	struct device **pd_dev;
	struct device_link **pd_link;
	int pd_count;

	void __iomem *engine;

	struct regmap *pmgr;

	struct drm_mm mm;
	struct drm_mm_node scratch_node;
	struct page *scratch_page;
	struct iommu_domain *domain;
	unsigned long shift;
	int irq;
	struct mutex iommu_lock;
	struct mutex engine_lock;

	/*
	 * Latest event-count overflow (line << 31 | count) and last event INFO
	 * word popped. Written under engine_lock by ane_tm_collect_events and
	 * read by the wedge report, so each engine reports its own.
	 */
	u32 last_overflow;
	u32 last_info;
	u32 last_tmst;
	struct list_head bo_list;

	bool removed;

	/* A failed completion pins the module and all live mappings. */
	atomic_t wedged;
	atomic_t client_open;
	/*
	 * ane_stats producer (out-of-tree coreglass producer contract).
	 * Counters and ring are preallocated at probe and read-only over
	 * sysfs/debugfs. The `stats` module parameter governs creation
	 * and the hot-path branch; see ane_stats.h for the union-rule
	 * contract. tmst is the raw TM timestamp ane_tm.c reads today
	 * (unknown unit: file header labels it as a raw tick).
	 */
	struct ane_stats_counters stats_ctrs;
	struct ane_stats_ring stats_ring;
	struct ane_stats_ring_entry *stats_slots;
	uint32_t stats_ring_n;
	struct dentry *stats_debugfs;

	/* Busy-queue performance level (ane_perf.c). */
	struct ane_perf perf;

	struct ane_wait wait;
};

/*
 * Per-client usage for DRM fdinfo (drm-engine-ane), one per open file.
 * The submit path writes it under engine_lock, so writers are already
 * serialized and the sequence count adds no lock or wait there. Readers
 * (show_fdinfo) never take engine_lock: they retry on the count. The
 * file outlives every ioctl on it, so a submission in flight keeps this
 * alive until it has completed and accounted its time.
 */
struct ane_file {
	seqcount_mutex_t seq;
	u64 busy_ns;	/* completed submissions, submit to completion */
	u64 jobs;	/* completed submissions, failed ones included */
	u64 start_ns;	/* submission in flight since; 0 when none */
};

struct ane_request {
	int qid;
	u32 nid;
	u32 td_size;
	u32 td_count;
	u32 btsp_iova;
	u32 bar[ANE_TILE_COUNT];
};

#endif /* __ANE_H__ */
