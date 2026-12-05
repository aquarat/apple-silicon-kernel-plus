// SPDX-License-Identifier: GPL-2.0-only OR MIT
/*
 * Busy-queue performance level for the T6001 H13 engine.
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
 *  - the ANE0 DVFS request slot in the PMP dashboard (slot 4 on T6001),
 *    through apple_pmp_dvfs_request().
 *
 * Policy. The first submit that finds no level requested raises it before
 * its job starts; a delayed work releases it hold_ms after the last job
 * completed, and closing the device or system sleep releases it at once.
 * Both run under engine_lock, so the level never changes while a job runs.
 * While a level is requested the policy holds a runtime-PM reference on the
 * engine, so the engine stays powered; once released, the usual autosuspend
 * delay applies. Any failure undoes what was set, keeps the engine at the
 * boot level and disables the policy until the driver is reloaded; the
 * submit that triggered it still runs. A wedged engine keeps its level: no
 * register outside the engine is touched until the machine restarts.
 */

#include <linux/delay.h>
#include <linux/device.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/ktime.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/pm_domain.h>
#include <linux/pm_runtime.h>
#include <linux/soc/apple/pmp-report.h>
#include <linux/sysfs.h>

#include "ane.h"
#include "ane_perf.h"

/* T6001 die 0: the engine's clock-control window and its ANE0 DVFS slot. */
#define ANE_DVFS_BASE		0x285868000ULL
#define ANE_DVFS_SIZE		0x4000
#define ANE_DVFS_CMD		0xa00
#define ANE_DVFS_ON		0x2000
#define ANE_DVFS_GO		BIT(31)
#define ANE_PMP_SLOT		4
#define ANE_PMP_REPORT_ID	0xa

#define ANE_PERF_HOLD_DEFAULT_MS	50
#define ANE_PERF_HOLD_MAX_MS		600000
#define ANE_PERF_FINI_TRIES		10
#define ANE_PERF_FINI_WAIT_MS		50

static unsigned int perf_level;
module_param(perf_level, uint, 0444);
MODULE_PARM_DESC(perf_level,
		 "Performance level requested while jobs are queued: 0 = off (default), 1 or 5. Needs the device tree's dvfs and perf resources and a running PMP; perf_level in sysfs changes it at run time");

static unsigned int perf_hold_ms = ANE_PERF_HOLD_DEFAULT_MS;
module_param(perf_hold_ms, uint, 0444);
MODULE_PARM_DESC(perf_hold_ms,
		 "Release the level this many ms after the last job (default 50, at most 600000)");

static bool ane_perf_level_valid(unsigned int level)
{
	return level == 0 || level == 1 || level == 5;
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

/* Submit path, engine_lock held, engine powered, before the job starts. */
void ane_perf_busy(struct ane_device *ane)
{
	struct ane_perf *p = &ane->perf;

	lockdep_assert_held(&ane->engine_lock);
	if (p->level && !p->raised && !p->failed)
		ane_perf_raise(ane);
}

/* Submit path, engine_lock held, after the job. */
void ane_perf_done(struct ane_device *ane)
{
	struct ane_perf *p = &ane->perf;

	lockdep_assert_held(&ane->engine_lock);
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
	mutex_unlock(&ane->engine_lock);
}

static int ane_perf_resources(struct ane_device *ane, int reg, int domain)
{
	struct ane_perf *p = &ane->perf;
	struct device *dev = ane->dev;
	struct device_node *np = dev->of_node, *parent = NULL;
	struct of_phandle_args entry = {};
	struct platform_device *pmp = NULL;
	struct device_link *link = NULL;
	struct resource res;
	void __iomem *dvfs;
	struct device *pd;
	u32 id;
	int err;

	err = of_address_to_resource(np, reg, &res);
	if (!err && (res.start != ANE_DVFS_BASE || resource_size(&res) != ANE_DVFS_SIZE))
		err = -EINVAL;
	if (!err)
		err = of_parse_phandle_with_args(np, "power-domains", "#power-domain-cells",
						 domain, &entry);
	if (err)
		return err;
	parent = of_get_parent(entry.np);
	if (entry.args_count || of_property_read_u32(entry.np, "reg", &id) ||
	    id != ANE_PMP_REPORT_ID || !of_device_is_available(entry.np) ||
	    !of_device_is_compatible(entry.np, "apple,t6000-pmp-v2-report-entry") ||
	    !parent || !of_device_is_compatible(parent, "apple,t6000-pmp-v2-report")) {
		err = -EINVAL;
		goto put;
	}
	pmp = of_find_device_by_node(parent);
	if (!pmp || apple_pmp_dvfs_slots(&pmp->dev) <= ANE_PMP_SLOT) {
		err = -ENODEV;
		goto put;
	}
	pd = dev_pm_domain_attach_by_id(dev, domain);
	if (IS_ERR_OR_NULL(pd)) {
		err = PTR_ERR_OR_ZERO(pd) ?: -ENODEV;
		goto put;
	}
	dvfs = devm_ioremap_resource(dev, &res);
	if (IS_ERR(dvfs)) {
		err = PTR_ERR(dvfs);
		goto detach;
	}
	/*
	 * The dashboard device must outlive every request written to it. A
	 * managed link cannot be deleted while this device is bound, so it is
	 * added last and goes away with the binding.
	 */
	link = device_link_add(dev, &pmp->dev, DL_FLAG_AUTOREMOVE_CONSUMER);
	if (!link) {
		err = -EINVAL;
		devm_iounmap(dev, dvfs);
		devm_release_mem_region(dev, res.start, resource_size(&res));
		goto detach;
	}
	p->dvfs = dvfs;
	p->pd = pd;
	p->report = &pmp->dev;
	p->slot = ANE_PMP_SLOT;
	of_node_put(parent);
	of_node_put(entry.np);
	return 0;

detach:
	dev_pm_domain_detach(pd, false);
put:
	if (pmp)
		put_device(&pmp->dev);
	of_node_put(parent);
	of_node_put(entry.np);
	return err;
}

/*
 * The resources are optional. A tree without them leaves the policy
 * unavailable and the driver otherwise unchanged; a tree with a broken
 * description logs why and does the same.
 */
void ane_perf_init(struct ane_device *ane)
{
	struct ane_perf *p = &ane->perf;
	struct device_node *np = ane->dev->of_node;
	int reg, domain, err;

	INIT_DELAYED_WORK(&p->release_work, ane_perf_release_work);
	p->hold_ms = min(perf_hold_ms, ANE_PERF_HOLD_MAX_MS);
	reg = of_property_match_string(np, "reg-names", "dvfs");
	domain = of_property_match_string(np, "power-domain-names", "perf");
	if (reg < 0 && domain < 0) {
		if (perf_level)
			dev_info(ane->dev, "performance level: not described by the device tree\n");
		return;
	}
	/* Includes -EPROBE_DEFER: the engine itself does not wait for it. */
	err = reg < 0 || domain < 0 ? -EINVAL : ane_perf_resources(ane, reg, domain);
	if (err) {
		dev_warn(ane->dev, "performance level unavailable: %d\n", err);
		return;
	}
	if (!ane_perf_level_valid(perf_level))
		dev_warn(ane->dev, "performance level %u not supported; policy off\n", perf_level);
	else
		p->level = perf_level;
	dev_info(ane->dev, "performance level %u while busy, released %u ms after the last job\n",
		 p->level, p->hold_ms);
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
	dev_pm_domain_detach(p->pd, false);
	put_device(p->report);
	p->pd = NULL;
	p->report = NULL;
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
	u64 raised_ns;
	ssize_t n;

	n = mutex_lock_interruptible(&ane->engine_lock);
	if (n)
		return n;
	raised_ns = p->raised_ns + (p->raised ? ktime_get_ns() - p->raised_at : 0);
	n = sysfs_emit(buf,
		       "state %s\nlevel %u\nhold_ms %u\nraised %u\nraises %llu\nreleases %llu\nnot_ready %llu\nraised_ms %llu\n"
		       "last_raise_us %u\nmax_raise_us %u\nlast_release_us %u\nmax_release_us %u\n"
		       "raised_on %#x\nraised_cmd %#x\nreleased_on %#x\nreleased_cmd %#x\nvote_stale %d\nerror %d\nerror_step %s\n",
		       ane_perf_state(ane), p->level, p->hold_ms, p->raised, p->raises,
		       p->releases, p->not_ready, div_u64(raised_ns, NSEC_PER_MSEC),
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
	&dev_attr_perf_state.attr,
	NULL,
};

const struct attribute_group ane_perf_group = {
	.attrs = ane_perf_attrs,
};
