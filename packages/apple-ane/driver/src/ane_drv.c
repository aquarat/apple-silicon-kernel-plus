// SPDX-License-Identifier: GPL-2.0-only OR MIT
/* Copyright 2022 Eileen Yoon */

#include <linux/atomic.h>
#include <linux/capability.h>
#include <linux/mfd/syscon.h>
#include <linux/of_address.h>
#include <linux/debugfs.h>
#include <linux/device.h>
#include <linux/iommu.h>
#include <linux/module.h>
#include <linux/of_device.h>
#include <linux/platform_device.h>
#include <linux/apple-ane-dart.h>
#include <linux/pm_domain.h>
#include <linux/pm_runtime.h>
#include <linux/scatterlist.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/sysfs.h>

#include <drm/drm_accel.h>
#include <drm/drm_drv.h>
#include <drm/drm_file.h>
#include <drm/drm_gem.h>
#include <drm/drm_ioctl.h>
#include <drm/drm_print.h>

#include "ane.h"
#include "ane_tm.h"

/*
 * Stats module parameter (ane_stats / ane_timeline producer side).
 * Default 1: producer enabled, sysfs/debugfs files exposed, counters
 * update on the hot path. stats=0 makes the hot path one predictable
 * branch and skips file creation entirely (the kernel still allocates
 * the struct fields; the branch is a single read on a non-atomic bool).
 */
static bool stats = true;
module_param(stats, bool, 0444);
MODULE_PARM_DESC(stats,
		 "Enable ane_stats sysfs and ane_timeline debugfs (default 1; 0 = hot path is a single predictable branch and no files are created)");

/*
 * Runtime PM autosuspend delay. The ANE power domains and its DARTs go
 * off this long after the last file open, ioctl or close, and the next
 * one powers them up again through ane_runtime_resume. 0 keeps the
 * device powered while the driver is bound. The live value is
 * power/autosuspend_delay_ms; "on" in power/control holds the device
 * powered without a reload.
 */
static int autosuspend_ms = 1500;
module_param(autosuspend_ms, int, 0444);
MODULE_PARM_DESC(autosuspend_ms,
		 "Power the ANE off this many ms after its last use (default 1500; 0 = keep it powered while the driver is bound)");

#define CMD_BUF_BDX 0
#define KRN_BUF_BDX 1

#define H13_READ_TARGET_IOVA 0x7f100000ULL

struct ane_bo {
	struct drm_gem_object base;
	struct list_head node;
	struct drm_mm_node *mm;
	u32 npages;
	struct page **pages;
	dma_addr_t iova;
};

#define to_bo(gem) (container_of(gem, struct ane_bo, base))

static struct ane_bo *bo_lookup(struct drm_file *file, u32 handle)
{
	struct drm_gem_object *gem = drm_gem_object_lookup(file, handle);
	if (!gem)
		return NULL;
	return to_bo(gem);
}

/* The device owns a fresh paging domain. Never unmap a conflicting PTE
 * and retry: that would hide a lifetime or address allocation error. */
static int ane_iommu_map_bo(struct ane_device *ane, struct ane_bo *bo, int prot)
{
	size_t size = bo->base.size;
	struct sg_table sgt;
	ssize_t mapped;
	int err;

	err = sg_alloc_table_from_pages(&sgt, bo->pages, bo->npages, 0, size,
					GFP_KERNEL);
	if (err)
		return err;
	mapped = iommu_map_sgtable(ane->domain, bo->iova, &sgt, prot);
	sg_free_table(&sgt);
	if (mapped < 0)
		return mapped;
	if (mapped != size) {
		if (mapped)
			iommu_unmap(ane->domain, bo->iova, mapped);
		return -EIO;
	}
	return 0;
}

/*
 * Buffers are mapped and unmapped only through the kernel-owned IOMMU
 * domain the device was attached to by its providers. apple-dart
 * programs every DART in the device's "iommus" list (TTBRs, stream
 * setup, invalidation and fault IRQs are all provider-owned);
 * iommu_unmap() flushes through the provider before returning, so pages
 * may be reclaimed once it succeeds.
 */
static int ane_iommu_map_pages(struct ane_device *ane, struct ane_bo *bo)
{
	int prot = IOMMU_READ | IOMMU_WRITE | IOMMU_CACHE;
	int err;

	lockdep_assert_held(&ane->engine_lock);
	if (bo->mm)
		return -EBUSY;

	bo->mm = kzalloc(sizeof(*bo->mm), GFP_KERNEL);
	if (!bo->mm)
		return -ENOMEM;

	mutex_lock(&ane->iommu_lock);

	/* reserve area from ANE address space */
	err = drm_mm_insert_node_generic(&ane->mm, bo->mm,
					 bo->base.size,
					 1UL << ane->shift, 0, 0);
	if (err < 0) {
		dev_err(ane->dev, "out of ANE space: %d\n", err);
		goto unlock;
	}

	bo->iova = bo->mm->start;

	err = ane_iommu_map_bo(ane, bo, prot);
	if (err < 0) {
		drm_mm_remove_node(bo->mm);
		bo->iova = 0;
	}

unlock:
	mutex_unlock(&ane->iommu_lock);
	if (err < 0) {
		kfree(bo->mm);
		bo->mm = NULL;
	}
	return err;
}

static void ane_iommu_unmap_pages(struct ane_device *ane, struct ane_bo *bo)
{
	struct drm_mm_node *mm = bo->mm;
	size_t size;
	size_t unmapped;
	size_t off;

	lockdep_assert_held(&ane->engine_lock);

	if (!mm)
		return;

	list_del_init(&bo->node);
	mutex_lock(&ane->iommu_lock);
	size = (size_t)bo->npages << ane->shift;
	/* One call: apple-dart flushes each DART once, not once per page. */
	unmapped = iommu_unmap(ane->domain, bo->iova, size);
	/* A short call stopped at a hole: try every later page, as the per-page loop did. */
	for (off = unmapped; off < size; off += 1UL << ane->shift) {
		dma_addr_t iova = bo->iova + off;
		size_t page = iommu_unmap(ane->domain, iova, 1UL << ane->shift);

		if (page != 1UL << ane->shift)
			dev_err(ane->dev, "unmap short at %#llx: %zu\n",
				(unsigned long long)iova, page);
	}
	drm_mm_remove_node(mm);
	bo->mm = NULL;
	bo->iova = 0;
	mutex_unlock(&ane->iommu_lock);

	kfree(mm);
}

static vm_fault_t ane_gem_vm_fault(struct vm_fault *vmf)
{
	struct vm_area_struct *vma = vmf->vma;
	struct drm_gem_object *gem = vma->vm_private_data;
	struct ane_bo *bo = to_bo(gem);
	struct page *page;
	pgoff_t offset;

	if (!bo->pages)
		return VM_FAULT_SIGBUS;

	offset = vmf->pgoff;
	if (offset >= bo->npages)
		return VM_FAULT_SIGBUS;
	page = bo->pages[offset];

	return vmf_insert_page(vma, vmf->address, page);
}

static const struct vm_operations_struct drm_gem_ane_vm_ops = {
	.open = drm_gem_vm_open,
	.close = drm_gem_vm_close,
	.fault = ane_gem_vm_fault,
};

/*
 * Sole destruction path for buffer objects: every reference (handles,
 * mmap vmas, lookups) funnels here. Nothing is reclaimed while the
 * engine is wedged, since DMA may still be reading the IOVA.
 */
static void ane_gem_free_object(struct drm_gem_object *gem)
{
	struct ane_device *ane = gem->dev->dev_private;
	struct ane_bo *bo = to_bo(gem);

	mutex_lock(&ane->engine_lock);
	if (bo->mm) {
		if (atomic_read(&ane->wedged)) {
			/* DMA may continue until the machine is reset. */
			dev_err(ane->dev, "wedged: preserving bo mapping\n");
			list_del_init(&bo->node);
			/* Retain the drm_mm node and page references until restart. */
			bo->mm = NULL;
			bo->pages = NULL;
		} else {
			ane_iommu_unmap_pages(ane, bo);
		}
	}
	mutex_unlock(&ane->engine_lock);

	if (bo->pages) {
		drm_gem_put_pages(gem, bo->pages, true, true);
		bo->pages = NULL;
	}
	drm_gem_object_release(gem);
	kfree(bo);
}

static int ane_gem_mmap(struct drm_gem_object *gem, struct vm_area_struct *vma);

/* For fdinfo: pages are pinned from BO_INIT until the object is freed. */
static enum drm_gem_object_status ane_gem_status(struct drm_gem_object *gem)
{
	return READ_ONCE(to_bo(gem)->pages) ? DRM_GEM_OBJECT_RESIDENT : 0;
}

static const struct drm_gem_object_funcs ane_gem_object_funcs = {
	.free = ane_gem_free_object,
	.status = ane_gem_status,
	.vm_ops = &drm_gem_ane_vm_ops,
	.mmap = ane_gem_mmap,
};

static int ane_bo_init(struct drm_device *drm, void *data,
		       struct drm_file *file)
{
	struct ane_device *ane = drm->dev_private;
	struct drm_ane_bo_init *args = data;
	struct drm_gem_object *gem;
	struct ane_bo *bo;
	int err;

	if (args->pad || !args->size || args->size > round_down((u64)U32_MAX, PAGE_SIZE))
		return -EINVAL;

	bo = kzalloc(sizeof(struct ane_bo), GFP_KERNEL);
	if (!bo)
		return -ENOMEM;
	INIT_LIST_HEAD(&bo->node);

	gem = &bo->base;
	gem->funcs = &ane_gem_object_funcs;
	err = drm_gem_object_init(drm, gem, round_up(args->size, PAGE_SIZE));
	if (err < 0) {
		drm_gem_private_object_fini(gem);
		goto free;
	}

	err = drm_gem_create_mmap_offset(gem);
	if (err < 0)
		goto put;

	args->offset = drm_vma_node_offset_addr(&gem->vma_node);

	bo->npages = gem->size >> PAGE_SHIFT;
	bo->pages = drm_gem_get_pages(gem);
	if (IS_ERR(bo->pages)) {
		err = PTR_ERR(bo->pages);
		bo->pages = NULL;
		goto put;
	}

	mutex_lock(&ane->engine_lock);
	if (ane->removed) {
		err = -ENODEV;
		goto unlock_put;
	}
	if (atomic_read(&ane->wedged)) {
		dev_err_ratelimited(ane->dev, "wedged: refusing bo init\n");
		err = -ENODEV;
		goto unlock_put;
	}

	err = ane_iommu_map_pages(ane, bo);
	if (err < 0)
		goto unlock_put;
	list_add_tail(&bo->node, &ane->bo_list);

	err = drm_gem_handle_create(file, gem, &args->handle);
	mutex_unlock(&ane->engine_lock);
	drm_gem_object_put(gem); /* handle (or error path) owns it now */
	return err;

unlock_put:
	mutex_unlock(&ane->engine_lock);
put:
	drm_gem_object_put(gem); /* routes through ane_gem_free_object() */
	return err;
free:
	kfree(bo);
	return err;
}

static int ane_bo_free(struct drm_device *drm, void *data,
		       struct drm_file *file)
{
	struct ane_device *ane = drm->dev_private;
	struct drm_ane_bo_free *args = data;
	struct ane_bo *bo;

	if (args->pad)
		return -EINVAL;

	mutex_lock(&ane->engine_lock);
	if (ane->removed) {
		mutex_unlock(&ane->engine_lock);
		return -ENODEV;
	}
	if (atomic_read(&ane->wedged)) {
		dev_err_ratelimited(ane->dev, "wedged: refusing bo free\n");
		mutex_unlock(&ane->engine_lock);
		return -ENODEV;
	}

	bo = bo_lookup(file, args->handle);
	mutex_unlock(&ane->engine_lock);
	if (!bo)
		return -EINVAL;

	/* Keep reference drops outside engine_lock: the final put enters
	 * ane_gem_free_object(), which owns that lock while unmapping. */
	drm_gem_handle_delete(file, args->handle);
	drm_gem_object_put(&bo->base);
	return 0;
}

/*
 * Per-client accounting (struct ane_file). Both writers run under
 * engine_lock with the same timestamps ane_stats uses, so the busy time
 * of all clients adds up to the device's busy_ns.
 */
static void ane_file_begin(struct ane_file *af, u64 start_ns)
{
	write_seqcount_begin(&af->seq);
	af->start_ns = start_ns;
	write_seqcount_end(&af->seq);
}

/*
 * The completion time is read inside the write section: a reader that
 * saw the submission in flight read its clock before this, so its live
 * value never exceeds the folded one and the reported time never goes
 * backwards. Returns that time for ane_stats.
 */
static u64 ane_file_complete(struct ane_file *af, u64 start_ns)
{
	u64 end_ns;

	write_seqcount_begin(&af->seq);
	end_ns = ktime_get_ns();
	af->start_ns = 0;
	if (end_ns > start_ns)
		af->busy_ns += end_ns - start_ns;
	af->jobs++;
	write_seqcount_end(&af->seq);
	return end_ns;
}

/* Busy time including the running part of a submission in flight. The
 * clock is read inside the read section (see ane_file_complete). */
static u64 ane_file_busy_ns(struct ane_file *af, u64 *jobs)
{
	unsigned int seq;
	u64 busy, start, now;

	do {
		seq = read_seqcount_begin(&af->seq);
		busy = af->busy_ns;
		start = af->start_ns;
		*jobs = af->jobs;
		now = ktime_get_ns();
	} while (read_seqcount_retry(&af->seq, seq));

	if (start && now > start)
		busy += now - start;
	return busy;
}

static int ane_submit(struct drm_device *drm, void *data, struct drm_file *file)
{
	struct ane_device *ane = drm->dev_private;
	struct ane_file *af = file->driver_priv;
	struct drm_ane_submit *args = data;
	struct drm_gem_object *gem[ANE_TILE_COUNT] = { 0 };
	struct drm_gem_object *btsp = NULL;
	struct ane_bo *bo;
	struct ane_request req;
	u64 job_ns = 0;
	int err;

	memset(&req, 0, sizeof(req));

	if (args->pad || !args->tsk_size || !args->td_count ||
	    args->td_count > 0xffff || args->td_size < 4 ||
	    args->td_size > 0x40000 || (args->td_size & 3) ||
	    !args->handles[CMD_BUF_BDX] || args->handles[KRN_BUF_BDX] ||
	    !args->btsp_handle) {
		return -EINVAL;
	}

	req.qid = 4;
	req.nid = ANE_FIFO_NID;
	req.td_size = args->td_size;
	req.td_count = args->td_count;

	for (int bdx = 0; bdx < ANE_TILE_COUNT; bdx++) {
		if (!args->handles[bdx])
			continue;
		bo = bo_lookup(file, args->handles[bdx]);
		if (!bo) {
			err = -EINVAL;
			goto put;
		}
		gem[bdx] = &bo->base;
		if (!bo->iova ||
		    ((bdx == CMD_BUF_BDX) &&
		     (args->tsk_size >= bo->base.size ||
		      round_up(args->tsk_size, ANE_CMD_GRAN) >= bo->base.size))) {
			err = -EINVAL;
			goto put;
		}
		req.bar[bdx] = lower_32_bits(bo->iova);
	}

	/*
	 * The microcode and weights are packed @ 16 gran for bank aligned
	 * access. Since this isn't page aligned, we represent the two as one
	 * buffer and calculate the delimiter (where the weights would start).
	 */
	req.bar[KRN_BUF_BDX] =
		req.bar[CMD_BUF_BDX] + round_up(args->tsk_size, ANE_CMD_GRAN);

	bo = bo_lookup(file, args->btsp_handle);
	if (!bo) {
		err = -EINVAL;
		goto put;
	}
	btsp = &bo->base;
	if (!bo->iova || args->td_size > bo->base.size) {
		err = -EINVAL;
		goto put;
	}
	req.btsp_iova = lower_32_bits(bo->iova);

	/*
	 * Lookup references are held across the synchronous execute and
	 * dropped only after ane_tm_execute() confirmed completion, so a
	 * concurrent BO_FREE cannot unmap a buffer the engine reads.
	 */
	mutex_lock(&ane->engine_lock);
	if (ane->removed) {
		err = -ENODEV;
		goto unlock;
	}
	/* The previous job may still be DMA-active. */
	if (atomic_read(&ane->wedged)) {
		dev_err_ratelimited(ane->dev, "wedged: refusing submit\n");
		err = -ECANCELED;
		goto unlock;
	}

	/* Raise the performance level before the job starts (no-op when off
	 * or already raised); a failure leaves the boot level. */
	ane_perf_busy(ane);

	err = ane_tm_enqueue(ane, &req);
	if (err < 0)
		goto unlock;

	/* Hot-path producer contract (ane_stats.h): record submit time,
	 * run, record completion with the captured TM timestamp. The
	 * stats branch is a single predictable if on a bool (default 1);
	 * stats=0 makes this no-op. engine_lock serializes the producer
	 * for this driver, so the union rule reduces to (end - start).
	 * The submitting file's fdinfo counters take the same two
	 * timestamps, and so does the performance level's busy window
	 * (its own when stats=0). */
	uint64_t stats_ticket = 0;
	uint64_t stats_submit_ns = 0;
	if (stats) {
		stats_submit_ns = ktime_get_ns();
		stats_ticket = ane_stats_begin(&ane->stats_ctrs,
					       &ane->stats_ring,
					       stats_submit_ns, req.td_count);
		ane_file_begin(af, stats_submit_ns);
	} else if (ane_perf_counting(ane)) {
		stats_submit_ns = ktime_get_ns();
	}
	err = ane_tm_execute(ane, &req);
	if (stats) {
		uint64_t stats_end_ns = ane_file_complete(af, stats_submit_ns);

		ane_stats_complete(&ane->stats_ctrs, &ane->stats_ring,
				   stats_ticket, stats_end_ns,
				   err ? (uint32_t)err : 0u,
				   ane->last_tmst);
		if (stats_end_ns > stats_submit_ns)
			job_ns = stats_end_ns - stats_submit_ns;
	} else if (stats_submit_ns) {
		job_ns = ktime_get_ns() - stats_submit_ns;
	}

unlock:
	/* Count the busy time and restart the release hold (no-ops when no
	 * level is requested). */
	ane_perf_done(ane, job_ns);
	mutex_unlock(&ane->engine_lock);
put:
	drm_gem_object_put(btsp);
	for (int bdx = 0; bdx < ANE_TILE_COUNT; bdx++) {
		if (gem[bdx])
			drm_gem_object_put(gem[bdx]);
	}
	return err;
}

static const struct drm_ioctl_desc ane_drm_ioctls[] = {
	DRM_IOCTL_DEF_DRV(ANE_BO_INIT, ane_bo_init, 0),
	DRM_IOCTL_DEF_DRV(ANE_BO_FREE, ane_bo_free, 0),
	DRM_IOCTL_DEF_DRV(ANE_SUBMIT, ane_submit, 0),
};

static ssize_t wedged_show(struct device *dev, struct device_attribute *attr,
			   char *buf)
{
	struct ane_device *ane = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%d\n", atomic_read(&ane->wedged));
}
static DEVICE_ATTR_RO(wedged);

/* Expose the qualification check, never the contents or a write interface. */
static ssize_t scratch_intact_show(struct device *dev, struct device_attribute *attr,
				   char *buf)
{
	struct ane_device *ane = dev_get_drvdata(dev);
	bool intact;

	mutex_lock(&ane->engine_lock);
	intact = !ane->removed && ane->scratch_page &&
		 !memchr_inv(page_address(ane->scratch_page), 0, PAGE_SIZE);
	mutex_unlock(&ane->engine_lock);
	return sysfs_emit(buf, "%u\n", intact);
}
static DEVICE_ATTR_RO(scratch_intact);

/* How submits wait for completion and how late they notice it (tm_wait). */
static ssize_t tm_wait_state_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	struct ane_device *ane = dev_get_drvdata(dev);
	ssize_t len;

	mutex_lock(&ane->engine_lock);
	len = ane_tm_wait_state_emit(ane, buf);
	mutex_unlock(&ane->engine_lock);
	return len;
}
static DEVICE_ATTR_RO(tm_wait_state);

static struct attribute *ane_dev_attrs[] = {
	&dev_attr_wedged.attr,
	&dev_attr_scratch_intact.attr,
	&dev_attr_tm_wait_state.attr,
	NULL,
};

static const struct attribute_group ane_dev_group = {
	.attrs = ane_dev_attrs,
};

static const struct attribute_group *ane_dev_groups[] = {
	&ane_dev_group,
	&ane_perf_group,
	NULL,
};

/*
 * ane_stats sysfs file (coreglass producer contract, no root needed):
 * mode 0444, ASCII "key value" lines, integers only. This wrapper is
 * the only place the platform drvdata is dereferenced, with its real
 * struct ane_device * type; formatting goes through the typed
 * accessor ane_stats_emit() (ane/include/ane_stats.h), which never
 * sees the device pointer — the first round's shared callback cast
 * dev_get_drvdata() to the counters and read the head of ane_device
 * instead (H217 defect 1). ane_timeline_fops lives in
 * ane/ane_stats_show.c.
 */
static ssize_t ane_stats_show(struct device *dev,
			      struct device_attribute *attr, char *buf)
{
	struct ane_device *ane = dev_get_drvdata(dev);

	return ane_stats_emit(buf, &ane->stats_ctrs);
}
static DEVICE_ATTR_RO(ane_stats);

extern const struct file_operations ane_timeline_fops;

/*
 * Allocate the producer state and create the sysfs/debugfs files when
 * the module parameter is set. stats=0 means no allocation and no
 * files; the hot path then takes the `if (stats)` branch to a no-op.
 */
static int ane_stats_init(struct ane_device *ane)
{
	struct dentry *root;
	int err;

	if (!stats)
		return 0;
	ane->stats_ring_n = 1u << ANE_STATS_RING_ORDER_DEFAULT;
	ane->stats_slots = kcalloc(ane->stats_ring_n,
				   sizeof(*ane->stats_slots), GFP_KERNEL);
	if (!ane->stats_slots)
		return -ENOMEM;
	ane_stats_counters_init(&ane->stats_ctrs, &ane->stats_ring,
				 ANE_STATS_RING_ORDER_DEFAULT);
	ane->stats_ring.slots = ane->stats_slots;
	err = device_create_file(ane->dev, &dev_attr_ane_stats);
	if (err) {
		kfree(ane->stats_slots);
		ane->stats_slots = NULL;
		return err;
	}
	/* Die-keyed directory name, deterministic from the node (not probe
	 * order): die 0 keeps the legacy "ane" (every die-0 consumer reads
	 * /sys/kernel/debug/ane/); die >= 1 names by dev_name
	 * (2285c04000.ane on T6002), so a die-1 node on its own — die 0 disabled —
	 * also gets the suffixed name. */
	{
		struct resource *eng = platform_get_resource(
			to_platform_device(ane->dev), IORESOURCE_MEM, 0);

		root = debugfs_create_dir((eng && (eng->start >> 37)) ?
						  dev_name(ane->dev) : "ane",
					  NULL);
	}
	if (IS_ERR(root)) {
		device_remove_file(ane->dev, &dev_attr_ane_stats);
		kfree(ane->stats_slots);
		ane->stats_slots = NULL;
		return PTR_ERR(root);
	}
	debugfs_create_file("ane_timeline", 0444, root, &ane->stats_ring,
			    &ane_timeline_fops);
	ane->stats_debugfs = root;
	return 0;
}

static void ane_stats_exit(struct ane_device *ane)
{
	if (!stats || !ane->stats_slots)
		return;
	debugfs_remove_recursive(ane->stats_debugfs);
	device_remove_file(ane->dev, &dev_attr_ane_stats);
	ane->stats_debugfs = NULL;
	kfree(ane->stats_slots);
	ane->stats_slots = NULL;
}

static int ane_drm_open(struct drm_device *drm, struct drm_file *file)
{
	struct ane_device *ane = drm->dev_private;
	struct ane_file *af;
	int err;

	if (!capable(CAP_SYS_RAWIO))
		return -EPERM;
	if (atomic_cmpxchg(&ane->client_open, 0, 1))
		return -EBUSY;

	af = kzalloc(sizeof(*af), GFP_KERNEL);
	if (!af) {
		atomic_set(&ane->client_open, 0);
		return -ENOMEM;
	}
	seqcount_mutex_init(&af->seq, &ane->engine_lock);

	/* Bring up power while the file context is created. A failed
	 * resume propagates; nothing is released that was not acquired. */
	err = pm_runtime_resume_and_get(ane->dev);
	if (err < 0) {
		kfree(af);
		atomic_set(&ane->client_open, 0);
		return err;
	}
	/* postclose frees it; a failed open never reaches postclose. */
	file->driver_priv = af;

	pm_runtime_mark_last_busy(ane->dev);
	pm_runtime_put_autosuspend(ane->dev);
	return 0;
}

/*
 * DRM client usage stats (Documentation/gpu/drm-usage-stats.rst). The
 * core prints drm-driver and drm-client-id; this adds the engine time
 * and the size of the client's buffers. Nothing here touches hardware
 * or waits for a submission. With stats=0 the engine keys are absent.
 */
static void ane_drm_show_fdinfo(struct drm_printer *p, struct drm_file *file)
{
	struct ane_file *af = file->driver_priv;

	if (stats && af) {
		u64 jobs;
		u64 busy = ane_file_busy_ns(af, &jobs);

		drm_printf(p, "drm-engine-ane:\t%llu ns\n", busy);
		drm_printf(p, "ane-jobs:\t%llu\n", jobs);
	}
	drm_show_memory_stats(p, file);
}

/*
 * The driver only owns three ioctls (ANE_BO_INIT, ANE_BO_FREE,
 * ANE_SUBMIT). Anything outside that table would otherwise fall through
 * the standard drm_ioctl path to legacy primary-node handlers that
 * dereference drm_device.unique, which an accel node never sets. Reject
 * such callers explicitly so they fail with -ENOTTY instead of oopsing.
 *
 * The accel pattern uses ane_drm_ioctls[] via drm_ioctl() (legacy pattern
 * from before DRM_ACCEL_FOPS landed drm_ioctl defaults), so this is a
 * belt-and-suspenders gate on top of the existing ioctls table.
 */
static long ane_drm_ioctl(struct file *file, unsigned int cmd,
			  unsigned long arg,
			  long (*dispatch)(struct file *, unsigned int,
					   unsigned long))
{
	struct drm_file *filp = file->private_data;
	struct drm_device *drm = filp->minor->dev;
	struct ane_device *ane = drm->dev_private;
	long err;

	if (!capable(CAP_SYS_RAWIO))
		return -EPERM;

	/* Reject anything outside the drm type ('d') namespace outright, and
	 * core ioctls that would read a DRM master the accel node does not
	 * have (GET_UNIQUE, GET_MAP, ... dereference NULL); clients need
	 * only VERSION from the core set.
	 *
	 * _IOC_TYPEMASK is the low 8 bits, which encode the *nr*, not the
	 * *type*. The type byte lives at offset _IOC_TYPESHIFT (8). Use
	 * _IOC_TYPE(cmd) to extract the right field; misuse here returns
	 * -ENOTTY for every legitimate ane_ioctl, which is exactly the
	 * regression committed and reverted in the lifecycle-reset series. */
	if (_IOC_TYPE(cmd) != DRM_IOCTL_BASE ||
	    (_IOC_NR(cmd) < DRM_COMMAND_BASE &&
	     _IOC_NR(cmd) != _IOC_NR(DRM_IOCTL_VERSION)) ||
	    _IOC_NR(cmd) >= DRM_COMMAND_END)
		return -ENOTTY;

	err = pm_runtime_resume_and_get(ane->dev);
	if (err < 0)
		return err;

	err = dispatch(file, cmd, arg);

	pm_runtime_mark_last_busy(ane->dev);
	pm_runtime_put_autosuspend(ane->dev);

	return err;
}

static long ane_drm_unlocked_ioctl(struct file *file, unsigned int cmd,
				   unsigned long arg)
{
	return ane_drm_ioctl(file, cmd, arg, drm_ioctl);
}

/* 32-bit callers get the same command filter and PM reference. */
#ifdef CONFIG_COMPAT
static long ane_drm_compat_ioctl(struct file *file, unsigned int cmd,
				 unsigned long arg)
{
	return ane_drm_ioctl(file, cmd, arg, drm_compat_ioctl);
}
#else
#define ane_drm_compat_ioctl NULL
#endif

/*
 * Hold power across the close: drm_release frees the file's BOs, and
 * each unmap flushes the DART TLBs. With the device suspended, apple-dart
 * would power the DARTs up and down again for every page. The device
 * reference outlives drm_release, which can drop the last drm_device
 * reference and free ane.
 */
static int ane_drm_release(struct inode *inode, struct file *file)
{
	struct drm_file *priv = file->private_data;
	struct device *dev = get_device(priv->minor->dev->dev);
	int err, pm_err;

	pm_err = pm_runtime_resume_and_get(dev);
	err = drm_release(inode, file);
	if (pm_err >= 0) {
		pm_runtime_mark_last_busy(dev);
		pm_runtime_put_autosuspend(dev);
	}
	put_device(dev);
	return err;
}

static void ane_drm_postclose(struct drm_device *drm, struct drm_file *file)
{
	struct ane_device *ane = drm->dev_private;

	/* With the only client gone no job can follow: drop the level now.
	 * ane_drm_release still holds the device powered here. */
	ane_perf_idle(ane, false);
	/* Every ioctl on this file has returned: nothing accounts to it. */
	kfree(file->driver_priv);
	file->driver_priv = NULL;
	atomic_set(&ane->client_open, 0);
}

static int ane_gem_mmap(struct drm_gem_object *gem, struct vm_area_struct *vma)
{
	struct ane_bo *bo = to_bo(gem);

	/*
	 * Set vm_pgoff (used as a fake buffer offset by DRM) to 0 and map the
	 * whole buffer from the start.
	 */
	vma->vm_pgoff = 0;

	if (vma_pages(vma) == 0)
		return -ENXIO;

	/* Pair a cacheable CPU mapping with the device's IOMMU_CACHE PTE. */
	vm_flags_set(vma, VM_MIXEDMAP | VM_DONTEXPAND | VM_DONTDUMP);
	vma->vm_page_prot = pgprot_decrypted(vm_get_page_prot(vma->vm_flags));

	return vm_map_pages(vma, bo->pages, bo->npages);
}

static const struct file_operations ane_drm_fops = {
	.owner = THIS_MODULE,
	.fop_flags = FOP_UNSIGNED_OFFSET,
	.open = accel_open,
	.release = ane_drm_release,
	.unlocked_ioctl = ane_drm_unlocked_ioctl,
	.compat_ioctl = ane_drm_compat_ioctl,
	.poll = drm_poll,
	.read = drm_read,
	.llseek = noop_llseek,
	.mmap = drm_gem_mmap,
	.show_fdinfo = drm_show_fdinfo,
};

static const struct drm_driver ane_drm_driver = {
	.driver_features = DRIVER_GEM | DRIVER_COMPUTE_ACCEL,
	.open = ane_drm_open,
	.postclose = ane_drm_postclose,
	.show_fdinfo = ane_drm_show_fdinfo,
	.ioctls = ane_drm_ioctls,
	.num_ioctls = ARRAY_SIZE(ane_drm_ioctls),
	.fops = &ane_drm_fops,
	.major = ANE_ABI_MAJOR,
	.name = "ane",
	.desc = "Apple Neural Engine driver",
};

static void ane_release_domain(void *data)
{
	struct ane_device *ane = data;

	iommu_detach_device(ane->domain, ane->dev);
	iommu_domain_free(ane->domain);
}

static int ane_iommu_domain_init(struct ane_device *ane)
{
	u64 min_iova, limit;

	struct iommu_domain *domain;
	int err;

	if (!device_iommu_mapped(ane->dev))
		return -EPROBE_DEFER;
	domain = iommu_paging_domain_alloc(ane->dev);
	if (IS_ERR(domain))
		return PTR_ERR(domain);
	/* iommu_attach_device rejects groups containing another device. */
	err = iommu_attach_device(domain, ane->dev);
	if (err) {
		iommu_domain_free(domain);
		return err;
	}
	ane->domain = domain;
	err = devm_add_action_or_reset(ane->dev, ane_release_domain, ane);
	if (err)
		return err;

	if (!(domain->pgsize_bitmap & PAGE_SIZE) ||
	    !domain->geometry.force_aperture)
		return -EINVAL;
	min_iova = max_t(u64, domain->geometry.aperture_start, PAGE_SIZE);
	limit = round_down(min_t(u64, domain->geometry.aperture_end, U32_MAX) + 1,
			   PAGE_SIZE);
	if (min_iova >= limit)
		return -EINVAL;
	min_iova = round_up(min_iova, PAGE_SIZE);
	if (min_iova >= limit)
		return -EINVAL;
	ane->shift = PAGE_SHIFT;
	drm_mm_init(&ane->mm, min_iova, limit - min_iova);

	return 0;
}

static void ane_detach_genpd(struct ane_device *ane)
{
	if (ane->pd_count <= 1)
		return;

	for (int i = ane->pd_count - 1; i >= 0; i--) {
		if (ane->pd_link[i])
			device_link_del(ane->pd_link[i]);
		if (!IS_ERR_OR_NULL(ane->pd_dev[i]))
			dev_pm_domain_detach(ane->pd_dev[i], true);
	}
}

static void ane_scratch_unmap(struct ane_device *ane)
{
	if (!ane->scratch_page)
		return;
	if (iommu_unmap(ane->domain, ane->scratch_node.start, PAGE_SIZE) == PAGE_SIZE)
		__free_page(ane->scratch_page);
	else
		dev_err(ane->dev, "short scratch unmap: retaining backing page\n");
	ane->scratch_page = NULL;
	drm_mm_remove_node(&ane->scratch_node);
}

static int ane_scratch_init(struct ane_device *ane)
{
	struct drm_mm_node *node = &ane->scratch_node;
	struct page *page;
	int ret;

	/* SID 15 reads this address even for a single H13 command. Its
	 * contents and transfer width are undocumented. Keep the tested RW
	 * attributes; neither expose this page nor overlap an application BO. */
	node->start = H13_READ_TARGET_IOVA;
	node->size = PAGE_SIZE;
	ret = drm_mm_reserve_node(&ane->mm, node);
	if (ret)
		return ret;
	page = alloc_page(GFP_KERNEL | __GFP_ZERO);
	if (!page) {
		ret = -ENOMEM;
		goto release_node;
	}
	ret = iommu_map(ane->domain, node->start, page_to_phys(page), PAGE_SIZE,
			IOMMU_READ | IOMMU_WRITE | IOMMU_CACHE, GFP_KERNEL);
	if (ret) {
		__free_page(page);
		goto release_node;
	}
	ane->scratch_page = page;
	return 0;

release_node:
	drm_mm_remove_node(node);
	return ret;
}

/* The engine's own domains come first; an optional sixth, "perf", is the
 * PMP report that ane_perf.c holds only while a level is requested. */
#define ANE_ENGINE_DOMAINS 5

static int ane_attach_genpd(struct ane_device *ane)
{
	struct device *dev = ane->dev;

	ane->pd_count = ANE_ENGINE_DOMAINS;

	ane->pd_dev = devm_kcalloc(dev, ane->pd_count, sizeof(*ane->pd_dev),
				   GFP_KERNEL);
	if (!ane->pd_dev)
		return -ENOMEM;

	ane->pd_link = devm_kcalloc(dev, ane->pd_count, sizeof(*ane->pd_link),
				    GFP_KERNEL);
	if (!ane->pd_link)
		return -ENOMEM;

	for (int i = 0; i < ane->pd_count; i++) {
		ane->pd_dev[i] = dev_pm_domain_attach_by_id(dev, i);
		if (IS_ERR_OR_NULL(ane->pd_dev[i])) {
			ane_detach_genpd(ane);
			return PTR_ERR_OR_ZERO(ane->pd_dev[i]) ?: -EPROBE_DEFER;
		}

		ane->pd_link[i] =
			device_link_add(dev, ane->pd_dev[i],
					DL_FLAG_STATELESS | DL_FLAG_PM_RUNTIME |
						DL_FLAG_RPM_ACTIVE);
		if (!ane->pd_link[i]) {
			ane_detach_genpd(ane);
			return -EINVAL;
		}
	}

	return 0;
}

/* H13 engine 0. Validate the board and suppliers before touching hardware. */
static const struct of_device_id ane_of_match[] = {
	{ .compatible = "apple,t6000-ane" },
	{ .compatible = "apple,t6001-ane" },
	{}
};

static bool ane_supported_board(void)
{
	return of_machine_is_compatible("apple,t6001") ||
	       (of_machine_is_compatible("apple,j314s") &&
		of_machine_is_compatible("apple,t6000"));
}

static int ane_validate_darts(struct device_node *np)
{
	int count = of_count_phandle_with_args(np, "iommus", "#iommu-cells");
	const bool pro = of_machine_is_compatible("apple,j314s");
	const char *dart = pro ? "apple,t6000-ane-dart" : "apple,t6001-ane-dart";

	if (count != 4 || !of_device_is_compatible(np, pro ? "apple,t6000-ane" : "apple,t6001-ane"))
		return -EINVAL;
	for (int i = 0; i < count; i++) {
		u64 base = 0x285800000ULL + (i == 3 ? 1 : i) * 0x10000;
		unsigned int sid = i == 3 ? 15 : 0;
		struct of_phandle_args provider;
		struct resource reg;
		u32 mask;
		int err;

		err = of_parse_phandle_with_args(np, "iommus", "#iommu-cells", i, &provider);
		if (err)
			return err;
		err = of_address_to_resource(provider.np, 0, &reg);
		if (!err)
			err = of_property_read_u32(provider.np, "apple,owned-stream-mask", &mask);
		if (!err && (!of_device_is_compatible(provider.np, dart) ||
			     of_property_count_strings(provider.np, "compatible") != 1 ||
			     mask != (base == 0x285810000ULL ? BIT(0) | BIT(15) : BIT(0)) ||
			     !of_device_is_available(provider.np) || provider.args_count != 1 ||
			     provider.args[0] != sid || reg.start != base ||
			     resource_size(&reg) != SZ_16K))
			err = -EINVAL;
		of_node_put(provider.np);
		if (err)
			return err;
	}
	return 0;
}

static int ane_validate_domains(struct device_node *np, struct device_node *pmgr)
{
	static const u32 offsets[] = { 0x2c8, 0xc010, 0xc018, 0xc020, 0xc028 };

	for (int i = 0; i < ARRAY_SIZE(offsets); i++) {
		struct of_phandle_args provider;
		u32 reg[2];
		int err;

		err = of_parse_phandle_with_args(np, "power-domains", "#power-domain-cells",
						 i, &provider);
		if (err)
			return err;
		err = of_property_read_u32_array(provider.np, "reg", reg, ARRAY_SIZE(reg));
		if (!err && (!of_device_is_compatible(provider.np, "apple,pmgr-pwrstate") ||
			     !of_device_is_available(provider.np) || provider.args_count ||
			     provider.np->parent != pmgr || reg[0] != offsets[i] || reg[1] != 4))
			err = -EINVAL;
		of_node_put(provider.np);
		if (err)
			return err;
	}
	return 0;
}

static int ane_platform_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *np = dev->of_node;
	struct of_phandle_args cpu;
	struct resource pmgr;
	struct resource *engine;
	struct ane_device *ane;
	struct drm_device *drm;
	int domains, err;

	if (!ane_supported_board() || PAGE_SIZE != SZ_16K)
		return -ENODEV;
	engine = platform_get_resource_byname(pdev, IORESOURCE_MEM, "engine");
	domains = of_count_phandle_with_args(np, "power-domains", "#power-domain-cells");
	if (!engine || engine->start != 0x285c04000ULL ||
	    resource_size(engine) != 0x24000 ||
	    (domains != ANE_ENGINE_DOMAINS &&
	     (domains != ANE_ENGINE_DOMAINS + 1 ||
	      of_property_match_string(np, "power-domain-names", "perf") != ANE_ENGINE_DOMAINS)))
		return -EINVAL;
	err = ane_validate_darts(np);
	if (err)
		return dev_err_probe(dev, err, "unexpected H13 DART resources\n");

	ane = devm_drm_dev_alloc(dev, &ane_drm_driver, struct ane_device, drm);
	if (IS_ERR(ane))
		return PTR_ERR(ane);

	platform_set_drvdata(pdev, ane);
	ane->dev = dev;

	drm = &ane->drm;
	drm->dev_private = ane;

	atomic_set(&ane->wedged, 0);
	err = of_parse_phandle_with_args(np, "power-domains", "#power-domain-cells", 0, &cpu);
	if (err)
		return err;
	err = of_address_to_resource(cpu.np->parent, 0, &pmgr);
	if (!err && (pmgr.start != 0x28e080000ULL || resource_size(&pmgr) < 0xc02c))
		err = -EINVAL;
	if (!err)
		err = ane_validate_domains(np, cpu.np->parent);
	if (!err) {
		ane->pmgr = syscon_node_to_regmap(cpu.np->parent);
		err = PTR_ERR_OR_ZERO(ane->pmgr);
	}
	of_node_put(cpu.np);
	if (err)
		return err;

	/* Managed power first: genpd links hold the ANE/DART supplier
	 * topology awake before any register is touched. */
	err = ane_attach_genpd(ane);
	if (err < 0) {
		dev_err(dev, "failed to attach power domains\n");
		return err;
	}

	ane->irq = platform_get_irq_byname(pdev, "ane");
	if (ane->irq < 0) {
		err = ane->irq;
		goto detach_genpd;
	}
	/* Poll the engine's completion events: this IRQ stays silent when a
	 * job ends. The DART fault IRQ remains entirely under apple-dart's
	 * control, including during a job. */

	/* Mapping only; no register access happens while unpowered. */
	ane->engine = devm_platform_ioremap_resource_byname(pdev, "engine");
	if (IS_ERR(ane->engine)) {
		err = PTR_ERR(ane->engine);
		goto detach_genpd;
	}

	mutex_init(&ane->iommu_lock);
	mutex_init(&ane->engine_lock);
	INIT_LIST_HEAD(&ane->bo_list);
	err = ane_iommu_domain_init(ane);
	if (err < 0)
		goto detach_genpd;
	/* Optional and off by default; never fails the probe. */
	ane_perf_init(ane);

	/*
	 * Managed runtime PM from here on. This resume is what raises the
	 * ANE partition: genpd powers the domain when the device resumes
	 * (through the platform bus for one power-domain entry, through the
	 * supplier links for several), and .runtime_resume then does the
	 * first engine MMIO. Marking the device active up front skips that
	 * resume, and on T6001 the engine window external-aborts while its
	 * partition is gated. Probe drops its reference at the end and the
	 * device autosuspends autosuspend_ms after its last use; a negative
	 * delay (autosuspend_ms=0) makes the PM core hold it powered.
	 */
	pm_runtime_set_autosuspend_delay(dev,
					 autosuspend_ms > 0 ? autosuspend_ms : -1);
	pm_runtime_use_autosuspend(dev);
	pm_runtime_enable(dev);
	err = pm_runtime_resume_and_get(dev);
	if (err < 0)
		goto disable_pm;

	err = ane_stats_init(ane);
	if (err < 0)
		goto put_pm;
	err = ane_scratch_init(ane);
	if (err)
		goto free_stats;

	/* Publish only after all state visible to SUBMIT is initialized. */
	err = drm_dev_register(drm, 0);
	if (err < 0) {
		ane_scratch_unmap(ane);
		goto free_stats;
	}

	dev_info(dev, "loaded ane\n");

	pm_runtime_mark_last_busy(dev);
	pm_runtime_put_autosuspend(dev);
	return 0;

free_stats:
	ane_stats_exit(ane);
put_pm:
	pm_runtime_put_noidle(dev);
disable_pm:
	ane_perf_fini(ane);
	pm_runtime_disable(dev);
	pm_runtime_dont_use_autosuspend(dev);
	drm_mm_takedown(&ane->mm);
detach_genpd:
	ane_detach_genpd(ane);
	return err;
}

static void ane_platform_remove(struct platform_device *pdev)
{
	struct ane_device *ane = platform_get_drvdata(pdev);
	struct ane_bo *bo, *tmp;

	/* Powered and pinned for the teardown: the unmaps below flush the
	 * DART TLBs, and no autosuspend may race the genpd detach. */
	pm_runtime_get_sync(ane->dev);
	ane_perf_fini(ane);

	mutex_lock(&ane->engine_lock);
	ane->removed = true;
	drm_dev_unplug(&ane->drm);

	/* Returning cannot stop forced removal or its devres cleanup. */
	if (atomic_read(&ane->wedged)) {
		dev_err(ane->dev,
			"forced removal of a wedged device is unsafe; reboot required\n");
		mutex_unlock(&ane->engine_lock);
		return;
	}

	ane_stats_exit(ane);

	list_for_each_entry_safe(bo, tmp, &ane->bo_list, node)
		ane_iommu_unmap_pages(ane, bo);
	ane_scratch_unmap(ane);
	drm_mm_takedown(&ane->mm);

	ane_detach_genpd(ane);

	pm_runtime_disable(ane->dev);
	pm_runtime_dont_use_autosuspend(ane->dev);
	pm_runtime_put_noidle(ane->dev);
	mutex_unlock(&ane->engine_lock);
}

static int __maybe_unused ane_runtime_suspend(struct device *dev)
{
	struct ane_device *ane = dev_get_drvdata(dev);

	return atomic_read(&ane->wedged) ? -EBUSY : 0;
}

static int __maybe_unused ane_runtime_resume(struct device *dev)
{
	if (!apple_ane_dart_ready(dev))
		return -EIO;
	return ane_tm_enable(dev_get_drvdata(dev));
}

/* A requested performance level never outlives the running system. */
static int __maybe_unused ane_system_suspend(struct device *dev)
{
	ane_perf_idle(dev_get_drvdata(dev), false);
	return pm_runtime_force_suspend(dev);
}

static void ane_platform_shutdown(struct platform_device *pdev)
{
	ane_perf_idle(platform_get_drvdata(pdev), true);
}

// clang-format off
static const struct dev_pm_ops ane_pm_ops = {
	SET_RUNTIME_PM_OPS(ane_runtime_suspend, ane_runtime_resume, NULL)
	SET_SYSTEM_SLEEP_PM_OPS(ane_system_suspend, pm_runtime_force_resume)
};
// clang-format on

static struct platform_driver ane_platform_driver = {
    .probe  = ane_platform_probe,
    .remove = ane_platform_remove,
    .shutdown = ane_platform_shutdown,
    .driver =
	{
	    .name	    = "ane",
	    .suppress_bind_attrs = true,
	    .dev_groups     = ane_dev_groups,
	    .pm             = pm_ptr(&ane_pm_ops),
	    .of_match_table = ane_of_match,
	},
};

static bool enable;
module_param(enable, bool, 0400);
MODULE_PARM_DESC(enable, "Enable the H13 ANE on a supported device tree (default false)");

static int __init ane_init(void)
{
	struct device_node *np;
	int err;

	if (!enable || !ane_supported_board() || PAGE_SIZE != SZ_16K)
		return -ENODEV;
	np = of_find_matching_node(NULL, ane_of_match);
	if (!np)
		return -ENODEV;
	err = of_device_is_available(np) ? ane_validate_darts(np) : -ENODEV;
	of_node_put(np);
	if (err)
		return err;
	err = request_module("apple-dart-ane");
	if (err)
		return err < 0 ? err : -ENODEV;
	return platform_driver_register(&ane_platform_driver);
}
module_init(ane_init);
MODULE_ALIAS("apple-ane");

static void __exit ane_exit(void)
{
	platform_driver_unregister(&ane_platform_driver);
}
module_exit(ane_exit);

MODULE_AUTHOR("Eileen Yoon");
MODULE_DESCRIPTION("Apple Neural Engine driver");
MODULE_VERSION(ANE_MODULE_VERSION);
MODULE_LICENSE("Dual MIT/GPL");
