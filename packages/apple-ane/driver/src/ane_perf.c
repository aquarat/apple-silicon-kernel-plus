// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * Performance level for the H13 engine on T6000 and T6001.
 *
 * Without a request the engine runs at the level the boot loader left (the
 * "boot level"). A request has three parts, set and withdrawn together:
 *
 *  - the engine's clock-control window (reg "dvfs"): clock control on and a
 *    level command, BIT(31) | previous << 4 | next, each step followed by a
 *    1-2 ms settle. This is the T6001 command protocol published in
 *    omarchy-ane v0.5.14 (ane/src/ane_dvfs.c);
 *  - the engine's PMP power-state report (power domain "perf", the PMP
 *    report entry for ANE_SYS), held on only while a level is requested;
 *  - the ANE0 DVFS request slot in the PMP dashboard, through
 *    apple_pmp_dvfs_request().
 *
 * Where these are is per SoC (ane_perf_socs[]). The resources come from the
 * device tree when it describes them (reg "dvfs", power domain "perf"; the
 * J314c tree with kernel patch 0074). The J314s tree that m1n1 passes on
 * describes neither: with perf_fixup=1 the driver supplies them itself
 * (ane_perf_fixup()).
 *
 * Policy. A submit that finds no level requested raises it before its job
 * starts: at once (perf_sustain_ms = 0, the busy-queue policy), or only
 * once the engine has been busy for perf_sustain_ms of the last
 * perf_window_ms (the sustained-busy policy), so short, sporadic work stays
 * at the boot level and only sustained work is raised. The busy time is the
 * driver's own accounting: submit to completion, the interval ane_stats and
 * fdinfo count. A delayed work releases the level hold_ms after the last
 * job completed, and closing the device or system sleep releases it at
 * once. Both run under engine_lock, so the level never changes while a job
 * runs. While a level is requested the policy holds a runtime-PM reference
 * on the engine, so the engine stays powered; once released, the usual
 * autosuspend delay applies. Any failure undoes what was set, keeps the
 * engine at the boot level and disables the policy until the driver is
 * reloaded; the submit that triggered it still runs. A wedged engine keeps
 * its level: no register outside the engine is touched until the machine
 * restarts.
 */

#include <linux/atomic.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/io.h>
#include <linux/ioport.h>
#include <linux/jiffies.h>
#include <linux/ktime.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/pm_domain.h>
#include <linux/pm_runtime.h>
#include <linux/slab.h>
#include <linux/soc/apple/pmp-report.h>
#include <linux/string.h>
#include <linux/sysfs.h>
#include <linux/unaligned.h>

#include "ane.h"
#include "ane_perf.h"

/*
 * Per SoC: the clock-control window, ANE0's DVFS slot and the ANE_SYS
 * power-state report. The M1 Pro (T6000) engine is the M1 Max's (T6001)
 * die-0 engine, and every value is the same; checked, not assumed, against
 * Apple's J314s and J314c DeviceTrees (macOS 13.5) and the running
 * machines' own PMP tables: the window is PMGR reg[39] on both; ANE_SYS is
 * PMGR device 11 with notify-pmp (report entry 0xa); the PMP's soc-device
 * table, which m1n1 copies from the ADT, has the same ANE0 record, the
 * fifth with a DVFS slot (slot 4), and the same SOC0_ANE_SYS DVFS domain.
 */
struct ane_perf_soc {
	const char *compatible;		/* the engine node */
	u64 dvfs_base;			/* clock-control window */
	u32 dvfs_size;
	u32 slot;			/* ANE0 SOC-DEV-DVFS slot */
	u32 report_id;			/* ANE_SYS power-state report entry */
	const char *report_path;	/* that entry in the firmware tree */
	const char *report_label;
};

#define ANE_PERF_REPORT_PATH	"/soc/pmp_report@28e3c0000/report@a"

static const struct ane_perf_soc ane_perf_socs[] = {
	{ "apple,t6001-ane", 0x285868000ULL, 0x4000, 4, 0xa,
	  ANE_PERF_REPORT_PATH, "pmp-ane-sys" },
	{ "apple,t6000-ane", 0x285868000ULL, 0x4000, 4, 0xa,
	  ANE_PERF_REPORT_PATH, "pmp-ane-sys" },
};

#define ANE_DVFS_CMD		0xa00
#define ANE_DVFS_ON		0x2000
#define ANE_DVFS_GO		BIT(31)

/*
 * The PMP's soc-device table as m1n1 copies it into the pmp node: one
 * 124-byte record per agent, a DVFS slot flag at +44, the name at +116;
 * slots are numbered in record order (kernel-plus patch 0046).
 */
#define ANE_SOC_DEV_SIZE	124
#define ANE_SOC_DEV_DVFS	44
#define ANE_SOC_DEV_NAME	116
#define ANE_SOC_DEV_NAMELEN	8

#define ANE_PERF_HOLD_DEFAULT_MS	50
#define ANE_PERF_HOLD_MAX_MS		600000
#define ANE_PERF_WINDOW_DEFAULT_MS	1000
#define ANE_PERF_WINDOW_MIN_MS		ANE_PERF_BUCKETS
#define ANE_PERF_WINDOW_MAX_MS		60000
#define ANE_PERF_FINI_TRIES		10
#define ANE_PERF_FINI_WAIT_MS		50

static unsigned int perf_level;
module_param(perf_level, uint, 0444);
MODULE_PARM_DESC(perf_level,
		 "Performance level requested while jobs are queued: 0 = off (default), 1 or 5. Needs the dvfs and perf resources (device tree, or perf_fixup) and a running PMP; perf_level in sysfs changes it at run time");

static unsigned int perf_hold_ms = ANE_PERF_HOLD_DEFAULT_MS;
module_param(perf_hold_ms, uint, 0444);
MODULE_PARM_DESC(perf_hold_ms,
		 "Release the level this many ms after the last job (default 50, at most 600000)");

static unsigned int perf_sustain_ms;
module_param(perf_sustain_ms, uint, 0444);
MODULE_PARM_DESC(perf_sustain_ms,
		 "Raise only once the engine has been busy this many ms within the last perf_window_ms; 0 = at the first job (default)");

static unsigned int perf_window_ms = ANE_PERF_WINDOW_DEFAULT_MS;
module_param(perf_window_ms, uint, 0444);
MODULE_PARM_DESC(perf_window_ms,
		 "Window for perf_sustain_ms (default 1000, 10 to 60000)");

static bool perf_fixup;
module_param(perf_fixup, bool, 0444);
MODULE_PARM_DESC(perf_fixup,
		 "If the device tree lacks the dvfs and perf resources, supply them from the driver: enable the ANE_SYS PMP report entry (until restart) and map the clock-control window (default 0)");

static bool ane_perf_level_valid(unsigned int level)
{
	return level == 0 || level == 1 || level == 5;
}

/*
 * The window sums the current bucket and the BUCKETS - 1 before it, so it
 * spans at least (BUCKETS - 1) / BUCKETS of window_ms: a sustain beyond
 * that could never be reached.
 */
static bool ane_perf_window_valid(unsigned int window_ms, unsigned int sustain_ms)
{
	return window_ms >= ANE_PERF_WINDOW_MIN_MS && window_ms <= ANE_PERF_WINDOW_MAX_MS &&
	       sustain_ms <= window_ms / ANE_PERF_BUCKETS * (ANE_PERF_BUCKETS - 1);
}

static void ane_perf_cmd(struct ane_perf *p, unsigned int previous, unsigned int next)
{
	writel(ANE_DVFS_GO | previous << 4 | next, p->dvfs + ANE_DVFS_CMD);
	usleep_range(1000, 2000);
}

static void ane_perf_fail(struct ane_device *ane, const char *step, int err)
{
	struct ane_perf *p = &ane->perf;

	if (p->failed)
		return;
	p->failed = true;
	p->error = err;
	p->error_step = step;
	dev_err(ane->dev, "performance level: %s failed (%d); staying at the boot level until reload\n",
		step, err);
}

static void ane_perf_stat(u32 *last, u32 *max, ktime_t start)
{
	s64 us = ktime_us_delta(ktime_get(), start);

	*last = min_t(s64, us, U32_MAX);
	*max = max(*max, *last);
}

/*
 * Busy time in the window, in ANE_PERF_BUCKETS buckets of window/BUCKETS;
 * a job counts in the bucket where it completed. engine_lock held.
 */
static u64 ane_perf_bucket_width(struct ane_perf *p)
{
	return div_u64((u64)p->window_ms * NSEC_PER_MSEC, ANE_PERF_BUCKETS);
}

static void ane_perf_advance(struct ane_perf *p, u64 now)
{
	u64 epoch = div64_u64(now, ane_perf_bucket_width(p));
	u64 n = epoch - p->bucket_epoch;

	if (n >= ANE_PERF_BUCKETS) {
		memset(p->bucket_ns, 0, sizeof(p->bucket_ns));
	} else {
		for (u64 i = 1; i <= n; i++)
			p->bucket_ns[(p->bucket_epoch + i) % ANE_PERF_BUCKETS] = 0;
	}
	p->bucket_epoch = epoch;
}

static u64 ane_perf_window_busy(struct ane_perf *p, u64 now)
{
	u64 sum = 0;

	ane_perf_advance(p, now);
	for (int i = 0; i < ANE_PERF_BUCKETS; i++)
		sum += p->bucket_ns[i];
	return sum;
}

static void ane_perf_reset_window(struct ane_perf *p)
{
	memset(p->bucket_ns, 0, sizeof(p->bucket_ns));
	p->bucket_epoch = 0;
}

/* engine_lock held; the engine is powered by the caller. */
static void ane_perf_raise(struct ane_device *ane)
{
	struct ane_perf *p = &ane->perf;
	unsigned int level = p->level;
	ktime_t start = ktime_get();
	const char *step;
	int err;

	if (!apple_pmp_dvfs_ready(p->report)) {
		if (!p->not_ready++)
			dev_info(ane->dev, "performance level: PMP not running; staying at the boot level\n");
		return;
	}
	err = pm_runtime_resume_and_get(ane->dev);
	if (err < 0) {
		ane_perf_fail(ane, "engine power", err);
		return;
	}
	if (readl(p->dvfs + ANE_DVFS_ON)) {
		/* Someone else has clock control: never take it over. */
		pm_runtime_put_noidle(ane->dev);
		ane_perf_fail(ane, "clock control already on", -EBUSY);
		return;
	}
	writel(1, p->dvfs + ANE_DVFS_ON);
	usleep_range(1000, 2000);
	ane_perf_cmd(p, 0, 0);
	err = pm_runtime_resume_and_get(p->pd);
	if (err < 0) {
		step = "PMP power-state report";
		goto off;
	}
	ane_perf_cmd(p, 0, level);
	err = apple_pmp_dvfs_request(p->report, p->slot,
				     APPLE_PMP_DVFS_VALID | APPLE_PMP_DVFS_SOC(level));
	if (err) {
		step = "PMP DVFS request";
		ane_perf_cmd(p, level, 0);
		pm_runtime_put_sync_suspend(p->pd);
		goto off;
	}
	p->raised = level;
	p->raises++;
	p->raised_at = ktime_get_ns();
	p->on_raised = readl(p->dvfs + ANE_DVFS_ON);
	p->cmd_raised = readl(p->dvfs + ANE_DVFS_CMD);
	ane_perf_stat(&p->last_raise_us, &p->max_raise_us, start);
	return;

off:
	ane_perf_cmd(p, 0, 0);
	writel(0, p->dvfs + ANE_DVFS_ON);
	pm_runtime_mark_last_busy(ane->dev);
	pm_runtime_put_autosuspend(ane->dev);
	ane_perf_fail(ane, step, err);
}

/*
 * Withdraw the DVFS request. pmp-report keeps the last value it wrote and
 * puts it back after system sleep, so a withdrawal that could not be
 * written (PMP not ready) is remembered and retried on the next release
 * path; until then the policy stays latched off.
 */
static int ane_perf_withdraw(struct ane_perf *p)
{
	int err = apple_pmp_dvfs_request(p->report, p->slot, APPLE_PMP_DVFS_VALID);

	p->vote_stale = err != 0;
	return err;
}

/* engine_lock held. Withdraws the request in the reverse order. */
static void ane_perf_release(struct ane_device *ane)
{
	struct ane_perf *p = &ane->perf;
	ktime_t start = ktime_get();
	int err, ret;

	if (atomic_read(&ane->wedged))
		return;
	if (!p->raised) {
		if (p->vote_stale)
			ane_perf_withdraw(p);
		return;
	}
	ane_perf_cmd(p, p->raised, 0);
	err = ane_perf_withdraw(p);
	usleep_range(1000, 2000);
	ret = pm_runtime_put_sync_suspend(p->pd);
	if (ret < 0 && !err)
		err = ret;
	ane_perf_cmd(p, 0, 0);
	writel(0, p->dvfs + ANE_DVFS_ON);
	p->on_released = readl(p->dvfs + ANE_DVFS_ON);
	p->cmd_released = readl(p->dvfs + ANE_DVFS_CMD);
	p->raised = 0;
	p->releases++;
	p->raised_ns += ktime_get_ns() - p->raised_at;
	ane_perf_stat(&p->last_release_us, &p->max_release_us, start);
	pm_runtime_mark_last_busy(ane->dev);
	pm_runtime_put_autosuspend(ane->dev);
	if (err)
		ane_perf_fail(ane, "release", err);
}

static void ane_perf_release_work(struct work_struct *work)
{
	struct ane_perf *p = container_of(to_delayed_work(work), struct ane_perf,
					  release_work);
	struct ane_device *ane = container_of(p, struct ane_device, perf);
	unsigned long due, now;

	mutex_lock(&ane->engine_lock);
	if (p->raised) {
		due = p->last_busy + msecs_to_jiffies(p->hold_ms);
		now = jiffies;
		if (time_before(now, due))
			mod_delayed_work(system_long_wq, &p->release_work, due - now);
		else
			ane_perf_release(ane);
	}
	mutex_unlock(&ane->engine_lock);
}

/*
 * Whether the submit path should time its job for the sustained-busy
 * policy when ane_stats is off. engine_lock held.
 */
bool ane_perf_counting(struct ane_device *ane)
{
	struct ane_perf *p = &ane->perf;

	return p->level && p->sustain_ms && !p->failed;
}

/* Submit path, engine_lock held, engine powered, before the job starts. */
void ane_perf_busy(struct ane_device *ane)
{
	struct ane_perf *p = &ane->perf;

	lockdep_assert_held(&ane->engine_lock);
	if (!p->level || p->raised || p->failed)
		return;
	if (p->sustain_ms &&
	    ane_perf_window_busy(p, ktime_get_ns()) < (u64)p->sustain_ms * NSEC_PER_MSEC) {
		p->deferred++;
		return;
	}
	ane_perf_raise(ane);
}

/* Submit path, engine_lock held, after the job; busy_ns is its busy time. */
void ane_perf_done(struct ane_device *ane, u64 busy_ns)
{
	struct ane_perf *p = &ane->perf;

	lockdep_assert_held(&ane->engine_lock);
	if (ane_perf_counting(ane) && busy_ns) {
		ane_perf_advance(p, ktime_get_ns());
		p->bucket_ns[p->bucket_epoch % ANE_PERF_BUCKETS] += busy_ns;
	}
	if (!p->raised)
		return;
	p->last_busy = jiffies;
	mod_delayed_work(system_long_wq, &p->release_work, msecs_to_jiffies(p->hold_ms));
}

/*
 * Release at once: last close, system sleep (stop = false) and shutdown
 * (stop = true: no later submit may raise it again). No locks held.
 */
void ane_perf_idle(struct ane_device *ane, bool stop)
{
	struct ane_perf *p = &ane->perf;

	if (!p->dvfs)
		return;
	cancel_delayed_work_sync(&p->release_work);
	mutex_lock(&ane->engine_lock);
	if (stop)
		WRITE_ONCE(p->level, 0);
	ane_perf_release(ane);
	/* The next client, or the work after a sleep, starts a new window. */
	ane_perf_reset_window(p);
	mutex_unlock(&ane->engine_lock);
}

static const struct ane_perf_soc *ane_perf_soc_of(struct device_node *np)
{
	for (int i = 0; i < ARRAY_SIZE(ane_perf_socs); i++)
		if (of_device_is_compatible(np, ane_perf_socs[i].compatible))
			return &ane_perf_socs[i];
	return NULL;
}

/*
 * Check the slot against this machine's own soc-device table. Return: 0 if
 * the slot holds ANE0, -ENODEV if there is no table (m1n1 did not start the
 * PMP), -EINVAL if the slot holds another agent.
 */
static int ane_perf_check_slot(struct device *dev, const struct ane_perf_soc *soc)
{
	char name[ANE_SOC_DEV_NAMELEN + 1] = "";
	struct device_node *np;
	unsigned int slot = 0;
	const u8 *tbl;
	int len, off, err = -ENODEV;

	np = of_find_compatible_node(NULL, NULL, "apple,t6000-pmp-v2");
	if (!np)
		return -ENODEV;
	tbl = of_get_property(np, "apple,tunable-soc-device", &len);
	if (tbl && len > 0 && !(len % ANE_SOC_DEV_SIZE)) {
		for (off = 0; off < len; off += ANE_SOC_DEV_SIZE) {
			if (!get_unaligned_le32(tbl + off + ANE_SOC_DEV_DVFS))
				continue;
			if (slot++ == soc->slot) {
				memcpy(name, tbl + off + ANE_SOC_DEV_NAME, ANE_SOC_DEV_NAMELEN);
				break;
			}
		}
		err = strcmp(name, "ANE0") ? -EINVAL : 0;
		if (err)
			dev_warn(dev, "performance level: PMP slot %u is \"%s\", not ANE0\n",
				 soc->slot, name);
	}
	of_node_put(np);
	return err;
}

/*
 * The ANE_SYS report entry and its dashboard. On success *pmpp holds a
 * reference to the dashboard device.
 */
static int ane_perf_check_entry(const struct ane_perf_soc *soc, struct device_node *entry,
				struct platform_device **pmpp)
{
	struct device_node *parent = of_get_parent(entry);
	struct platform_device *pmp;
	int err = -EINVAL;
	u32 id;

	if (of_property_read_u32(entry, "reg", &id) || id != soc->report_id ||
	    !of_device_is_compatible(entry, "apple,t6000-pmp-v2-report-entry") ||
	    !parent || !of_device_is_compatible(parent, "apple,t6000-pmp-v2-report"))
		goto out;
	err = -ENODEV;
	pmp = of_find_device_by_node(parent);
	if (!pmp)
		goto out;
	if (apple_pmp_dvfs_slots(&pmp->dev) <= soc->slot) {
		put_device(&pmp->dev);
		goto out;
	}
	*pmpp = pmp;
	err = 0;
out:
	of_node_put(parent);
	return err;
}

/* Map the window; the PMGR's registers take only non-posted writes. */
static void __iomem *ane_perf_map(struct device *dev, const struct ane_perf_soc *soc,
				  struct resource *res)
{
	if (res->start != soc->dvfs_base || resource_size(res) != soc->dvfs_size)
		return IOMEM_ERR_PTR(-EINVAL);
	return devm_ioremap_resource(dev, res);
}

static int ane_perf_link(struct ane_device *ane, struct platform_device *pmp,
			 void __iomem *dvfs, struct resource *res)
{
	struct ane_perf *p = &ane->perf;
	struct device *dev = ane->dev;

	/*
	 * The dashboard device must outlive every request written to it. A
	 * managed link cannot be deleted while this device is bound, so it is
	 * added last and goes away with the binding.
	 */
	if (!device_link_add(dev, &pmp->dev, DL_FLAG_AUTOREMOVE_CONSUMER)) {
		devm_iounmap(dev, dvfs);
		devm_release_mem_region(dev, res->start, resource_size(res));
		return -EINVAL;
	}
	p->dvfs = dvfs;
	p->report = &pmp->dev;
	p->slot = p->soc->slot;
	return 0;
}

/* The resources as the device tree describes them (J314c with 0074). */
static int ane_perf_resources(struct ane_device *ane, int reg, int domain)
{
	struct ane_perf *p = &ane->perf;
	struct device *dev = ane->dev;
	struct device_node *np = dev->of_node;
	struct of_phandle_args entry = {};
	struct platform_device *pmp = NULL;
	struct resource res;
	void __iomem *dvfs;
	struct device *pd;
	int err;

	err = of_address_to_resource(np, reg, &res);
	if (!err && (res.start != p->soc->dvfs_base || resource_size(&res) != p->soc->dvfs_size))
		err = -EINVAL;
	if (!err)
		err = of_parse_phandle_with_args(np, "power-domains", "#power-domain-cells",
						 domain, &entry);
	if (err)
		return err;
	err = -EINVAL;
	if (!entry.args_count && of_device_is_available(entry.np))
		err = ane_perf_check_entry(p->soc, entry.np, &pmp);
	of_node_put(entry.np);
	if (err)
		return err;
	pd = dev_pm_domain_attach_by_id(dev, domain);
	if (IS_ERR_OR_NULL(pd)) {
		err = PTR_ERR_OR_ZERO(pd) ?: -ENODEV;
		goto put;
	}
	dvfs = ane_perf_map(dev, p->soc, &res);
	if (IS_ERR(dvfs)) {
		err = PTR_ERR(dvfs);
		goto detach;
	}
	err = ane_perf_link(ane, pmp, dvfs, &res);
	if (err)
		goto detach;
	p->pd = pd;
	return 0;

detach:
	dev_pm_domain_detach(pd, false);
put:
	put_device(&pmp->dev);
	return err;
}

static atomic_t ane_perf_vdev_seq = ATOMIC_INIT(0);

static void ane_perf_vdev_release(struct device *dev)
{
	kfree(dev);
}

/*
 * Take our device out of the domain and remove it. genpd refuses (-EAGAIN)
 * during a system sleep transition; retry as genpd's own detach does, and
 * if it still refuses, leave the device in place rather than free a device
 * the domain still lists.
 */
static void ane_perf_vdev_remove(struct device *dev, struct device *vdev)
{
	int err;

	pm_runtime_disable(vdev);
	for (int i = 0; i < ANE_PERF_FINI_TRIES; i++) {
		err = pm_genpd_remove_device(vdev);
		if (err != -EAGAIN)
			break;
		msleep(ANE_PERF_FINI_WAIT_MS);
	}
	if (err) {
		dev_warn(dev, "performance level: %s stays in its domain (%d) until restart\n",
			 dev_name(vdev), err);
		return;
	}
	device_unregister(vdev);
}

/*
 * The firmware-tree fixup (perf_fixup=1). The J314s tree has the ANE_SYS
 * report entry, disabled and without a phandle, and no clock-control
 * window. Enable the entry: the platform bus creates its device and
 * pmp-report registers its domain, powered off, as for the encoder's entry
 * that apple-ave enables at run time. Then put a device of our own in that
 * domain and map the window from the SoC table. The entry stays enabled
 * until restart: disabling it again would remove the domain's provider
 * device, which pmp-report does not unregister.
 */
static int ane_perf_fixup(struct ane_device *ane)
{
	struct ane_perf *p = &ane->perf;
	const struct ane_perf_soc *soc = p->soc;
	struct device *dev = ane->dev;
	struct of_phandle_args spec = {};
	struct platform_device *pmp = NULL, *epdev = NULL;
	struct device_node *entry;
	struct device *vdev;
	struct resource res;
	void __iomem *dvfs;
	const char *label;
	int err;

	entry = of_find_node_by_path(soc->report_path);
	if (!entry)
		return -ENODEV;
	err = of_property_read_string(entry, "label", &label);
	if (!err && strcmp(label, soc->report_label))
		err = -EINVAL;
	if (!err)
		err = ane_perf_check_entry(soc, entry, &pmp);
	if (err)
		goto put_entry;
	if (!of_device_is_available(entry)) {
		struct of_changeset *cset = kzalloc(sizeof(*cset), GFP_KERNEL);

		if (!cset) {
			err = -ENOMEM;
			goto put_pmp;
		}
		of_changeset_init(cset);
		err = of_changeset_update_prop_string(cset, entry, "status", "okay");
		if (!err)
			err = of_changeset_apply(cset);
		/* Never reverts: an applied update stays in the live tree. */
		of_changeset_destroy(cset);
		kfree(cset);
		if (err) {
			dev_warn(dev, "performance level: enabling %pOF failed (%d)%s\n", entry, err,
				 of_device_is_available(entry) ? "; it stays enabled until restart" : "");
			goto put_pmp;
		}
		dev_info(dev, "performance level: enabled %pOF until restart\n", entry);
	}

	/*
	 * The entry's device registers the domain; link to it as the tree
	 * path's power-domains reference would, so it cannot go first.
	 */
	epdev = of_find_device_by_node(entry);
	if (!epdev || !epdev->dev.driver) {
		err = -ENODEV;
		goto put_epdev;
	}
	if (!device_link_add(dev, &epdev->dev, DL_FLAG_AUTOREMOVE_CONSUMER)) {
		err = -EINVAL;
		goto put_epdev;
	}

	vdev = kzalloc(sizeof(*vdev), GFP_KERNEL);
	if (!vdev) {
		err = -ENOMEM;
		goto put_epdev;
	}
	device_initialize(vdev);
	vdev->parent = dev;
	vdev->release = ane_perf_vdev_release;
	/*
	 * Numbered within a load of the module. A wedged unload leaves its
	 * device behind; the engine then needs a restart anyway, and until
	 * then a reload finds the name taken and the level unavailable.
	 */
	err = dev_set_name(vdev, "perf.%u", atomic_inc_return(&ane_perf_vdev_seq));
	if (!err)
		err = device_add(vdev);
	if (err) {
		put_device(vdev);
		goto put_epdev;
	}
	spec.np = entry;
	err = of_genpd_add_device(&spec, vdev);
	if (err) {
		/* The entry's domain is not registered: no level. */
		device_unregister(vdev);
		goto put_epdev;
	}
	pm_runtime_enable(vdev);

	res = DEFINE_RES_MEM_NAMED(soc->dvfs_base, soc->dvfs_size, "dvfs");
	res.flags |= IORESOURCE_MEM_NONPOSTED;
	dvfs = ane_perf_map(dev, soc, &res);
	if (IS_ERR(dvfs)) {
		err = PTR_ERR(dvfs);
		goto remove;
	}
	err = ane_perf_link(ane, pmp, dvfs, &res);
	if (err)
		goto remove;
	p->pd = vdev;
	p->pd_own = true;
	p->fixup = true;
	put_device(&epdev->dev);
	of_node_put(entry);
	return 0;

remove:
	ane_perf_vdev_remove(dev, vdev);
put_epdev:
	if (epdev)
		put_device(&epdev->dev);
put_pmp:
	put_device(&pmp->dev);
put_entry:
	of_node_put(entry);
	return err;
}

static void ane_perf_detach(struct ane_device *ane)
{
	struct ane_perf *p = &ane->perf;

	if (p->pd_own)
		ane_perf_vdev_remove(ane->dev, p->pd);
	else
		dev_pm_domain_detach(p->pd, false);
	p->pd = NULL;
	p->pd_own = false;
}

/*
 * The resources are optional. A tree without them leaves the policy
 * unavailable (unless perf_fixup supplies them) and the driver otherwise
 * unchanged; a tree with a broken description logs why and does the same.
 */
void ane_perf_init(struct ane_device *ane)
{
	struct ane_perf *p = &ane->perf;
	struct device_node *np = ane->dev->of_node;
	int reg, domain, err;

	INIT_DELAYED_WORK(&p->release_work, ane_perf_release_work);
	p->hold_ms = min(perf_hold_ms, ANE_PERF_HOLD_MAX_MS);
	if (ane_perf_window_valid(perf_window_ms, perf_sustain_ms)) {
		p->window_ms = perf_window_ms;
		p->sustain_ms = perf_sustain_ms;
	} else {
		dev_warn(ane->dev, "performance level: window %u ms / sustain %u ms not supported; raising at the first job\n",
			 perf_window_ms, perf_sustain_ms);
		p->window_ms = ANE_PERF_WINDOW_DEFAULT_MS;
	}
	p->soc = ane_perf_soc_of(np);
	if (!p->soc)
		return;
	reg = of_property_match_string(np, "reg-names", "dvfs");
	domain = of_property_match_string(np, "power-domain-names", "perf");
	if (reg < 0 && domain < 0 && !perf_fixup) {
		if (perf_level)
			dev_info(ane->dev, "performance level: not described by the device tree\n");
		return;
	}
	/*
	 * The slot must hold ANE0 in this machine's own table. The fixup
	 * needs the table; a tree-described slot is used without one, as
	 * before.
	 */
	err = ane_perf_check_slot(ane->dev, p->soc);
	if (reg < 0 && domain < 0) {
		if (!err)
			err = ane_perf_fixup(ane);
	} else if (err != -EINVAL) {
		/* Includes -EPROBE_DEFER: the engine itself does not wait for it. */
		err = reg < 0 || domain < 0 ? -EINVAL : ane_perf_resources(ane, reg, domain);
	}
	if (err) {
		dev_warn(ane->dev, "performance level unavailable: %d\n", err);
		return;
	}
	if (!ane_perf_level_valid(perf_level))
		dev_warn(ane->dev, "performance level %u not supported; policy off\n", perf_level);
	else
		p->level = perf_level;
	dev_info(ane->dev, "performance level %u while busy (%s), %s, released %u ms after the last job\n",
		 p->level, p->fixup ? "driver-supplied resources" : "device tree",
		 p->sustain_ms ? "after sustained work" : "from the first job", p->hold_ms);
	if (p->sustain_ms)
		dev_info(ane->dev, "performance level: raised after %u ms busy within %u ms\n",
			 p->sustain_ms, p->window_ms);
}

void ane_perf_fini(struct ane_device *ane)
{
	struct ane_perf *p = &ane->perf;

	if (!p->dvfs)
		return;
	mutex_lock(&ane->engine_lock);
	p->level = 0;
	ane_perf_release(ane);
	mutex_unlock(&ane->engine_lock);
	cancel_delayed_work_sync(&p->release_work);
	if (p->raised)
		return;	/* wedged: keep everything until the restart */
	/*
	 * Nothing will retry a withdrawal once the driver is gone, and
	 * pmp-report puts its last value back after system sleep. Give the
	 * PMP a bounded chance to take it, then say plainly what is left.
	 */
	for (int i = 0; p->vote_stale && i < ANE_PERF_FINI_TRIES; i++) {
		msleep(ANE_PERF_FINI_WAIT_MS);
		mutex_lock(&ane->engine_lock);
		if (apple_pmp_dvfs_ready(p->report))
			ane_perf_withdraw(p);
		mutex_unlock(&ane->engine_lock);
	}
	if (p->vote_stale)
		dev_warn(ane->dev,
			 "PMP not running: DVFS slot %u keeps its last request until restart\n",
			 p->slot);
	ane_perf_detach(ane);
	put_device(p->report);
	p->report = NULL;
	/* A later last close must find nothing to release. */
	p->dvfs = NULL;
	p->vote_stale = false;
}

static ssize_t perf_level_show(struct device *dev, struct device_attribute *attr,
			       char *buf)
{
	struct ane_device *ane = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%u\n", READ_ONCE(ane->perf.level));
}

static ssize_t perf_level_store(struct device *dev, struct device_attribute *attr,
				const char *buf, size_t count)
{
	struct ane_device *ane = dev_get_drvdata(dev);
	struct ane_perf *p = &ane->perf;
	unsigned int level;
	int err;

	err = kstrtouint(buf, 0, &level);
	if (err)
		return err;
	if (!ane_perf_level_valid(level))
		return -EINVAL;
	mutex_lock(&ane->engine_lock);
	if (level && !p->dvfs)
		err = -ENODEV;
	else if (level && (p->failed || ane->removed))
		err = -EIO;
	else if (level && atomic_read(&ane->wedged))
		err = -ECANCELED;
	if (!err) {
		/* A new level applies from the next submit. */
		if (p->raised != level)
			ane_perf_release(ane);
		if (!p->level)
			ane_perf_reset_window(p);
		WRITE_ONCE(p->level, level);
	}
	mutex_unlock(&ane->engine_lock);
	return err ? err : count;
}
static DEVICE_ATTR_RW(perf_level);

static ssize_t perf_hold_ms_show(struct device *dev, struct device_attribute *attr,
				 char *buf)
{
	struct ane_device *ane = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%u\n", READ_ONCE(ane->perf.hold_ms));
}

static ssize_t perf_hold_ms_store(struct device *dev, struct device_attribute *attr,
				  const char *buf, size_t count)
{
	struct ane_device *ane = dev_get_drvdata(dev);
	struct ane_perf *p = &ane->perf;
	unsigned int ms;
	int err;

	err = kstrtouint(buf, 0, &ms);
	if (err)
		return err;
	if (ms > ANE_PERF_HOLD_MAX_MS)
		return -EINVAL;
	mutex_lock(&ane->engine_lock);
	WRITE_ONCE(p->hold_ms, ms);
	if (p->raised)
		mod_delayed_work(system_long_wq, &p->release_work, 0);
	mutex_unlock(&ane->engine_lock);
	return count;
}
static DEVICE_ATTR_RW(perf_hold_ms);

static ssize_t perf_sustain_ms_show(struct device *dev, struct device_attribute *attr,
				    char *buf)
{
	struct ane_device *ane = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%u\n", READ_ONCE(ane->perf.sustain_ms));
}

static ssize_t perf_sustain_ms_store(struct device *dev, struct device_attribute *attr,
				     const char *buf, size_t count)
{
	struct ane_device *ane = dev_get_drvdata(dev);
	struct ane_perf *p = &ane->perf;
	unsigned int ms;
	int err;

	err = kstrtouint(buf, 0, &ms);
	if (err)
		return err;
	mutex_lock(&ane->engine_lock);
	if (!ane_perf_window_valid(p->window_ms, ms)) {
		err = -EINVAL;
	} else {
		/* The window counts only while sustain is set: start afresh. */
		if (!p->sustain_ms)
			ane_perf_reset_window(p);
		WRITE_ONCE(p->sustain_ms, ms);
	}
	mutex_unlock(&ane->engine_lock);
	return err ? err : count;
}
static DEVICE_ATTR_RW(perf_sustain_ms);

static ssize_t perf_window_ms_show(struct device *dev, struct device_attribute *attr,
				   char *buf)
{
	struct ane_device *ane = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%u\n", READ_ONCE(ane->perf.window_ms));
}

static ssize_t perf_window_ms_store(struct device *dev, struct device_attribute *attr,
				    const char *buf, size_t count)
{
	struct ane_device *ane = dev_get_drvdata(dev);
	struct ane_perf *p = &ane->perf;
	unsigned int ms;
	int err;

	err = kstrtouint(buf, 0, &ms);
	if (err)
		return err;
	mutex_lock(&ane->engine_lock);
	if (!ane_perf_window_valid(ms, p->sustain_ms)) {
		err = -EINVAL;
	} else {
		WRITE_ONCE(p->window_ms, ms);
		ane_perf_reset_window(p);
	}
	mutex_unlock(&ane->engine_lock);
	return err ? err : count;
}
static DEVICE_ATTR_RW(perf_window_ms);

static const char *ane_perf_state(struct ane_device *ane)
{
	struct ane_perf *p = &ane->perf;

	if (!p->dvfs)
		return "unavailable";
	if (p->failed)
		return "failed";
	if (p->raised)
		return "raised";
	return p->level ? "idle" : "off";
}

/* "key value" lines; software state only, no register access. */
static ssize_t perf_state_show(struct device *dev, struct device_attribute *attr,
			       char *buf)
{
	struct ane_device *ane = dev_get_drvdata(dev);
	struct ane_perf *p = &ane->perf;
	u64 raised_ns, busy_ns = 0;
	ssize_t n;

	n = mutex_lock_interruptible(&ane->engine_lock);
	if (n)
		return n;
	raised_ns = p->raised_ns + (p->raised ? ktime_get_ns() - p->raised_at : 0);
	if (p->sustain_ms)
		busy_ns = ane_perf_window_busy(p, ktime_get_ns());
	n = sysfs_emit(buf,
		       "state %s\nsource %s\nlevel %u\nhold_ms %u\nsustain_ms %u\nwindow_ms %u\nwindow_busy_ms %llu\n"
		       "raised %u\nraises %llu\nreleases %llu\ndeferred %llu\nnot_ready %llu\nraised_ms %llu\n"
		       "last_raise_us %u\nmax_raise_us %u\nlast_release_us %u\nmax_release_us %u\n"
		       "raised_on %#x\nraised_cmd %#x\nreleased_on %#x\nreleased_cmd %#x\nvote_stale %d\nerror %d\nerror_step %s\n",
		       ane_perf_state(ane), !p->dvfs ? "none" : p->fixup ? "fixup" : "tree",
		       p->level, p->hold_ms, p->sustain_ms, p->window_ms,
		       div_u64(busy_ns, NSEC_PER_MSEC), p->raised, p->raises,
		       p->releases, p->deferred, p->not_ready, div_u64(raised_ns, NSEC_PER_MSEC),
		       p->last_raise_us, p->max_raise_us, p->last_release_us,
		       p->max_release_us, p->on_raised, p->cmd_raised, p->on_released,
		       p->cmd_released, p->vote_stale, p->error, p->error_step ?: "none");
	mutex_unlock(&ane->engine_lock);
	return n;
}
static DEVICE_ATTR_RO(perf_state);

static struct attribute *ane_perf_attrs[] = {
	&dev_attr_perf_level.attr,
	&dev_attr_perf_hold_ms.attr,
	&dev_attr_perf_sustain_ms.attr,
	&dev_attr_perf_window_ms.attr,
	&dev_attr_perf_state.attr,
	NULL,
};

const struct attribute_group ane_perf_group = {
	.attrs = ane_perf_attrs,
};
