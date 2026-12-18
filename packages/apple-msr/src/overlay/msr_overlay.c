// SPDX-License-Identifier: GPL-2.0-only
/*
 * msr-overlay: adds the MSR (scaler and colour-space converter) node and its
 * DART to a running t6000/t6001 device tree that has none, so apple-msr can
 * bind without a new boot image.
 *
 * The nodes are the Asahi Linux 7.3 tree's t600x-dieX.dtsi msr0 nodes
 * (msr@40b000000, iommu@40b200000) for die 0, with two corrections from
 * Apple's device tree for t6001:
 *  - that tree gives the MSR interrupts 1185/1187 and its DART 1186, but the
 *    hardware uses 1085/1087 and 1086 (with 1185 no completion interrupt
 *    ever arrives);
 *  - that tree lists "apple,t6000-dart" first for the DART, but this one is
 *    of the t8110 type (like the AVD's), whose registers sit elsewhere.
 *    Driven as a t6000 DART it never gets a page table and its streams stay
 *    disabled, so no job completes:
 *
 *   msr@40b000000 {
 *       compatible = "apple,t6000-msr";
 *       reg = <0x4 0xb000000 0x0 0x28000>, <0x4 0xb210000 0x0 0x4000>,
 *             <0x4 0xb204000 0x0 0x4000>;
 *       reg-names = "base", "piodma", "dpe";
 *       interrupts = <AIC_IRQ 0 1085 4>, <AIC_IRQ 0 1087 4>;
 *       interrupt-names = "base", "piodma";
 *       iommus = <&msr_dart0 0>, <&msr_dart0 1>;
 *       power-domains = <&ps_msr0>, <&ps_msr0_ase_core>;
 *   };
 *   msr_dart0: iommu@40b200000 {
 *       compatible = "apple,t8110-dart";
 *       reg = <0x4 0xb200000 0x0 0x4000>;
 *       interrupts = <AIC_IRQ 0 1086 4>;
 *       power-domains = <&ps_msr0>;
 *       #iommu-cells = <1>;
 *   };
 *
 * Phandles are resolved on the live tree: the AIC by compatible, the power
 * domains by their "label" property (msr0, msr0_ase_core; with pmp=1 the
 * PMP report entry pmp-msr0 replaces msr0 as the first domain). A domain
 * nothing referenced has no phandle; one is assigned.
 *
 * t8112 (M2) gets its own node (msr@263000000, interrupts 733/735, DART 734,
 * domains msr / msr_ase_core, report pmp-msr), as in Apple's tree and the Asahi
 * 7.3 tree. t6000 and t6001 (one die, /soc); t6002 die 0 (/soc@200000000, same child
 * addresses and labels) only with t6002=1, as it has not run on hardware.
 * The overlay cannot be removed: there
 * is no module_exit, because unbinding the DART from a powered-down block can
 * hang the fabric. Load once per boot.
 */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/slab.h>

static bool pmp;
module_param(pmp, bool, 0444);
MODULE_PARM_DESC(pmp, "use the PMP report entry pmp-msr0 as the first power domain (needs a running PMP)");

static bool t6002;
module_param(t6002, bool, 0444);
MODULE_PARM_DESC(t6002, "allow t6002 (M1 Ultra, die 0's MSR; not tested on hardware)");

static bool pmp_enable_report;
module_param(pmp_enable_report, bool, 0444);
MODULE_PARM_DESC(pmp_enable_report, "with pmp=1: set the pmp-msr0 report entry's status to okay if it is disabled");

static struct of_changeset ocs, ocs_msr, ocs_rep;
static bool dart_applied;

/* Turns a disabled PMP report entry on (its device then probes as a power domain). */
static int enable_report(const char *label)
{
	struct device_node *np;
	const char *l;
	int ret;

	for_each_node_with_property(np, "#power-domain-cells") {
		if (of_property_read_string(np, "label", &l) || strcmp(l, label))
			continue;
		if (of_device_is_available(np)) {
			of_node_put(np);
			return 0;
		}
		of_changeset_init(&ocs_rep);
		ret = of_changeset_update_prop_string(&ocs_rep, np, "status", "okay");
		ret = ret ?: of_changeset_apply(&ocs_rep);
		if (ret)
			of_changeset_destroy(&ocs_rep);
		else
			pr_info("msr-overlay: enabled %pOF (%s)\n", np, label);
		of_node_put(np);
		return ret;
	}
	pr_err("msr-overlay: no node labelled %s\n", label);
	return -ENODEV;
}

static struct device_node *find_pd(const char *label)
{
	struct device_node *np, *hit = NULL;
	const char *l;

	for_each_node_with_property(np, "#power-domain-cells") {
		if (of_property_read_string(np, "label", &l) || strcmp(l, label))
			continue;
		if (hit) {
			pr_err("msr-overlay: two power domains labelled %s\n", label);
			of_node_put(np);
			of_node_put(hit);
			return ERR_PTR(-EEXIST);
		}
		hit = of_node_get(np);
	}
	if (!hit) {
		pr_err("msr-overlay: no power domain labelled %s\n", label);
		return ERR_PTR(-ENODEV);
	}
	if (!of_device_is_available(hit)) {
		pr_err("msr-overlay: power domain %s (%pOF) is disabled\n", label, hit);
		of_node_put(hit);
		return ERR_PTR(-ENODEV);
	}
	return hit;
}

static phandle max_phandle(void)
{
	struct device_node *np;
	phandle max = 0;

	for (np = of_find_all_nodes(NULL); np; np = of_find_all_nodes(np))
		if (np->phandle > max)
			max = np->phandle;
	return max;
}

/* Gives np a phandle in the changeset if it has none. */
static int ensure_phandle(struct device_node *np, phandle *next, phandle *out)
{
	int ret;

	if (np->phandle) {
		*out = np->phandle;
		return 0;
	}
	*out = (*next)++;
	ret = of_changeset_add_prop_u32(&ocs, np, "phandle", *out);
	if (ret)
		return ret;
	/* The property alone does not set the field lookups use. */
	np->phandle = *out;
	pr_info("msr-overlay: assigned phandle %#x to %pOF\n", *out, np);
	return 0;
}

static const char * const msr_reg_names[] = { "base", "piodma", "dpe" };
static const char * const msr_irq_names[] = { "base", "piodma" };

/* What differs between the SoCs this overlay knows. */
struct msr_ov_soc {
	const char *msr_name, *dart_name, *msr_compat;
	const char *dart_compat[2];
	unsigned int n_dart_compat;
	u32 msr_reg[12], dart_reg[4];
	u32 irq_base, irq_piodma, irq_dart;
	const char *pd_block, *pd_report, *pd_ase;
};

static const struct msr_ov_soc msr_ov_t600x = {
	.msr_name = "msr@40b000000", .dart_name = "iommu@40b200000",
	.msr_compat = "apple,t6000-msr",
	/* not "apple,t6000-dart": that selects another register layout */
	.dart_compat = { "apple,t8110-dart" }, .n_dart_compat = 1,
	.msr_reg = { 0x4, 0x0b000000, 0x0, 0x28000, 0x4, 0x0b210000, 0x0, 0x4000,
		     0x4, 0x0b204000, 0x0, 0x4000 },
	.dart_reg = { 0x4, 0x0b200000, 0x0, 0x4000 },
	.irq_base = 1085, .irq_piodma = 1087, .irq_dart = 1086,
	.pd_block = "msr0", .pd_report = "pmp-msr0", .pd_ase = "msr0_ase_core",
};

/* Apple's t8112 device tree and the Asahi 7.3 tree agree on these. */
static const struct msr_ov_soc msr_ov_t8112 = {
	.msr_name = "msr@263000000", .dart_name = "iommu@263200000",
	.msr_compat = "apple,t8112-msr",
	.dart_compat = { "apple,t8112-dart", "apple,t8110-dart" }, .n_dart_compat = 2,
	.msr_reg = { 0x2, 0x63000000, 0x0, 0x28000, 0x2, 0x63210000, 0x0, 0x4000,
		     0x2, 0x63204000, 0x0, 0x4000 },
	.dart_reg = { 0x2, 0x63200000, 0x0, 0x4000 },
	.irq_base = 733, .irq_piodma = 735, .irq_dart = 734,
	.pd_block = "msr", .pd_report = "pmp-msr", .pd_ase = "msr_ase_core",
};

/* AIC2 specifier: <AIC_IRQ [die] irq IRQ_TYPE_LEVEL_HIGH>, die 0 */
static unsigned int aic_spec(u32 *out, u32 cells, u32 irq)
{
	unsigned int n = 0;

	out[n++] = 0;
	if (cells == 4)
		out[n++] = 0;
	out[n++] = irq;
	out[n++] = 4;
	return n;
}

static int __init msr_overlay_init(void)
{
	const struct msr_ov_soc *d = &msr_ov_t600x;
	struct device_node *soc = NULL, *aic = NULL, *pd0 = NULL, *pd1 = NULL;
	struct device_node *ps = NULL, *msr, *dart, *np;
	phandle next, aic_ph, pd0_ph, pd1_ph, ps_ph, dart_ph;
	u32 irqs[8], dart_irq[4], iommus[4], pds[2];
	u32 acells, scells, icells;
	unsigned int n;
	int ret;

	if (of_machine_is_compatible("apple,t8112")) {
		d = &msr_ov_t8112;
		soc = of_find_node_by_path("/soc");
	} else if (of_machine_is_compatible("apple,t6002")) {
		/* die 0's bus; the same child addresses, interrupts and labels */
		if (!t6002) {
			pr_err("msr-overlay: t6002 has not been tested; load with t6002=1 to try\n");
			return -ENODEV;
		}
		soc = of_find_node_by_path("/soc@200000000");
	} else if (of_machine_is_compatible("apple,t6000") ||
		   of_machine_is_compatible("apple,t6001")) {
		soc = of_find_node_by_path("/soc");
	} else {
		pr_err("msr-overlay: only t6000/t6001/t8112 (and t6002 die 0) are supported\n");
		return -ENODEV;
	}
	if (!soc)
		return -ENODEV;
	if (of_property_read_u32(soc, "#address-cells", &acells) ||
	    of_property_read_u32(soc, "#size-cells", &scells) ||
	    acells != 2 || scells != 2) {
		pr_err("msr-overlay: /soc is not #address-cells = #size-cells = 2\n");
		ret = -EINVAL;
		goto out;
	}
	for_each_child_of_node(soc, np) {
		if (!strcmp(np->full_name, d->msr_name) ||
		    !strcmp(np->full_name, d->dart_name)) {
			pr_err("msr-overlay: %pOF already exists; nothing to do\n", np);
			of_node_put(np);
			ret = -EEXIST;
			goto out;
		}
	}

	aic = of_find_compatible_node(NULL, NULL, "apple,aic2");
	if (!aic || !of_property_read_bool(aic, "interrupt-controller") ||
	    of_property_read_u32(aic, "#interrupt-cells", &icells) ||
	    (icells != 3 && icells != 4)) {
		pr_err("msr-overlay: no usable apple,aic2 interrupt controller\n");
		ret = -ENODEV;
		goto out;
	}
	/* The DART always sits on the block's domain; the MSR's first may be the PMP entry. */
	ps = find_pd(d->pd_block);
	if (IS_ERR(ps)) {
		ret = PTR_ERR(ps);
		ps = NULL;
		goto out;
	}
	if (pmp && pmp_enable_report) {
		ret = enable_report(d->pd_report);
		if (ret)
			goto out;
	}
	pd0 = find_pd(pmp ? d->pd_report : d->pd_block);
	if (IS_ERR(pd0)) {
		ret = PTR_ERR(pd0);
		pd0 = NULL;
		goto out;
	}
	pd1 = find_pd(d->pd_ase);
	if (IS_ERR(pd1)) {
		ret = PTR_ERR(pd1);
		pd1 = NULL;
		goto out;
	}

	of_changeset_init(&ocs);
	next = max_phandle() + 1;
	ret = ensure_phandle(aic, &next, &aic_ph);
	ret = ret ?: ensure_phandle(ps, &next, &ps_ph);
	ret = ret ?: ensure_phandle(pd0, &next, &pd0_ph);
	ret = ret ?: ensure_phandle(pd1, &next, &pd1_ph);
	if (ret)
		goto out_cs;
	dart_ph = next++;

	/* The DART first, so it is there when the MSR device looks for it. */
	dart = of_changeset_create_node(&ocs, soc, d->dart_name);
	if (!dart) {
		ret = -ENOMEM;
		goto out_cs;
	}
	n = aic_spec(dart_irq, icells, d->irq_dart);
	ret = of_changeset_add_prop_string_array(&ocs, dart, "compatible", d->dart_compat,
						 d->n_dart_compat);
	ret = ret ?: of_changeset_add_prop_u32_array(&ocs, dart, "reg", d->dart_reg,
						     ARRAY_SIZE(d->dart_reg));
	ret = ret ?: of_changeset_add_prop_u32(&ocs, dart, "interrupt-parent", aic_ph);
	ret = ret ?: of_changeset_add_prop_u32_array(&ocs, dart, "interrupts", dart_irq, n);
	ret = ret ?: of_changeset_add_prop_u32(&ocs, dart, "power-domains", ps_ph);
	ret = ret ?: of_changeset_add_prop_u32(&ocs, dart, "#iommu-cells", 1);
	ret = ret ?: of_changeset_add_prop_u32(&ocs, dart, "phandle", dart_ph);
	if (ret)
		goto out_cs;
	/*
	 * Attaching a node sets its phandle from the "phandle" property it
	 * has at that moment, and a changeset attaches the node before it adds
	 * the properties: the DART would end up with phandle 0 and the MSR's
	 * "iommus" would point nowhere. So the DART goes in first, its own
	 * changeset; then its phandle is set, then the MSR is added.
	 */
	ret = of_changeset_apply(&ocs);
	if (ret)
		goto out_cs;
	dart->phandle = dart_ph;
	dart_applied = true;

	of_changeset_init(&ocs_msr);
	msr = of_changeset_create_node(&ocs_msr, soc, d->msr_name);
	if (!msr) {
		ret = -ENOMEM;
		goto out_cs;
	}
	n = aic_spec(irqs, icells, d->irq_base);
	n += aic_spec(irqs + n, icells, d->irq_piodma);
	iommus[0] = dart_ph; iommus[1] = 0;
	iommus[2] = dart_ph; iommus[3] = 1;
	pds[0] = pd0_ph;
	pds[1] = pd1_ph;
	ret = of_changeset_add_prop_string(&ocs_msr, msr, "compatible", d->msr_compat);
	ret = ret ?: of_changeset_add_prop_u32_array(&ocs_msr, msr, "reg", d->msr_reg,
						     ARRAY_SIZE(d->msr_reg));
	ret = ret ?: of_changeset_add_prop_string_array(&ocs_msr, msr, "reg-names",
							msr_reg_names,
							ARRAY_SIZE(msr_reg_names));
	ret = ret ?: of_changeset_add_prop_u32(&ocs_msr, msr, "interrupt-parent", aic_ph);
	ret = ret ?: of_changeset_add_prop_u32_array(&ocs_msr, msr, "interrupts", irqs, n);
	ret = ret ?: of_changeset_add_prop_string_array(&ocs_msr, msr, "interrupt-names",
							msr_irq_names,
							ARRAY_SIZE(msr_irq_names));
	ret = ret ?: of_changeset_add_prop_u32_array(&ocs_msr, msr, "iommus", iommus, 4);
	ret = ret ?: of_changeset_add_prop_u32_array(&ocs_msr, msr, "power-domains", pds, 2);
	if (ret)
		goto out_cs_msr;

	ret = of_changeset_apply(&ocs_msr);
	if (ret)
		goto out_cs_msr;
	pr_info("msr-overlay: added %pOF (phandle %#x) and %pOF (power domains %pOF, %pOF)\n",
		dart, dart->phandle, msr, pd0, pd1);
	goto out;

out_cs_msr:
	of_changeset_destroy(&ocs_msr);
	/* The DART stays: removing it again is what must not happen. */
	if (dart_applied)
		pr_err("msr-overlay: the MSR node failed (%d); the DART node stays\n", ret);
	goto out;
out_cs:
	of_changeset_destroy(&ocs);
out:
	of_node_put(pd1);
	of_node_put(pd0);
	of_node_put(ps);
	of_node_put(aic);
	of_node_put(soc);
	return ret;
}
module_init(msr_overlay_init);

MODULE_DESCRIPTION("Add the t6000/t6001/t8112 MSR scaler node to a device tree that lacks it");
MODULE_LICENSE("GPL");
