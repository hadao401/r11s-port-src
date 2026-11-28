// SPDX-License-Identifier: GPL-2.0
/*
 * r11s_cprdump - read-only reconnaissance of the SDM660 CPRh (CPR3) voltage
 * controller of the OPPO R11s.  Nothing here writes to hardware.
 *
 * Register map comes from the vendor driver drivers/regulator/cpr3-regulator.c
 * (4.4 BSP) and the vendor DTB nodes:
 *   apc0 (pwrcl / silver) CPRh @ 0x179c8000, fuse_base @ 0x00784000
 *   apc1 (perfcl / gold)  CPRh @ 0x179c4000
 *   APM block             @ 0x179d0000
 *   APCLUS0_L2_SAW4_PMIC_STS @ 0x17912c18 (per vendor panic-reg-addr-list)
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/io.h>
#include <linux/init.h>
#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/of.h>
#include <linux/of_clk.h>

/* <dt-bindings/clock/qcom,gcc-sdm660.h> */
#define R11S_GCC_HMSS_RBCPR_CLK		59

#define APCS_APM_BASE	0x179d0000UL
#define APCS_SAW_BASE	0x17912000UL
#define EFUSE_BASE	0x00784000UL

struct cpr_base {
	const char *name;
	unsigned long addr;
};

static const struct cpr_base cprs[] = {
	{ "apc0/silver", 0x179c8000UL },
	{ "apc1/gold",   0x179c4000UL },
};

static void __iomem *apm, *saw, *efuse;
static struct clk *rbcpr_clk;

/* The CPRh register block is only accessible while its GCC branch clock
 * (gcc_hmss_rbcpr_clk) runs; no mainline consumer enables it, so resolve it
 * through the clock provider directly. */
static int r11s_enable_rbcpr_clock(void)
{
	struct device_node *gcc_np;
	struct of_phandle_args args = { 0 };
	int rc;

	gcc_np = of_find_compatible_node(NULL, NULL, "qcom,gcc-sdm660");
	if (!gcc_np) {
		pr_err("r11s-cprdump: gcc-sdm660 node not found\n");
		return -ENODEV;
	}
	args.np = gcc_np;
	args.args_count = 1;
	args.args[0] = R11S_GCC_HMSS_RBCPR_CLK;

	rbcpr_clk = of_clk_get_from_provider(&args);
	of_node_put(gcc_np);
	if (IS_ERR(rbcpr_clk)) {
		rc = PTR_ERR(rbcpr_clk);
		pr_err("r11s-cprdump: of_clk_get_from_provider failed rc=%d\n", rc);
		rbcpr_clk = NULL;
		return rc;
	}

	rc = clk_prepare_enable(rbcpr_clk);
	if (rc) {
		pr_err("r11s-cprdump: clk_prepare_enable failed rc=%d\n", rc);
		return rc;
	}
	pr_info("r11s-cprdump: gcc_hmss_rbcpr_clk enabled, rate=%lu\n",
		clk_get_rate(rbcpr_clk));
	return 0;
}

static void dump_cpr(const struct cpr_base *c)
{
	void __iomem *b;
	u32 ctl, hwcl, st, sq;
	int i;

	b = ioremap(c->addr, 0x4000);
	if (!b) {
		pr_err("r11s-cprdump: ioremap %s failed\n", c->name);
		return;
	}

	ctl = readl_relaxed(b + 0x004);
	hwcl = readl_relaxed(b + 0x3000);
	st = readl_relaxed(b + 0x008);
	sq = readl_relaxed(b + 0x014);

	pr_info("r11s-cprdump: %s ctl=%08x (loop_en=%u idle=%u count_mode=%u repeat=%u)\n",
		c->name, ctl, ctl & 1, (ctl >> 1) & 0x1f, (ctl >> 6) & 3,
		ctl >> 9);
	pr_info("r11s-cprdump: %s hw_closed_loop=%08x (%s) status=%08x step_quot=%08x (min=%u max=%u)\n",
		c->name, hwcl,
		(hwcl & 1) ? "DISABLED" : "ENABLED",
		st, sq, sq & 0x3f, (sq >> 6) & 0x3f);
	pr_info("r11s-cprdump: %s timer_auto_cont=%08x mid_cont=%08x up_dn_cont=%08x pd_throttle=%08x\n",
		c->name, readl_relaxed(b + 0x00C), readl_relaxed(b + 0x3004),
		readl_relaxed(b + 0x3008), readl_relaxed(b + 0x0E8));
	pr_info("r11s-cprdump: %s cont_cmd=%08x thresh0=%08x ro_mask0=%08x\n",
		c->name, readl_relaxed(b + 0x800), readl_relaxed(b + 0x808),
		readl_relaxed(b + 0x80C));
	pr_info("r11s-cprdump: %s result0=%08x result1(quot min/max,ro min/max)=%08x result2=%08x\n",
		c->name, readl_relaxed(b + 0x810), readl_relaxed(b + 0x814),
		readl_relaxed(b + 0x818));
	pr_info("r11s-cprdump: %s irq_en=%08x irq_status=%08x last_meas=%08x\n",
		c->name, readl_relaxed(b + 0x81C), readl_relaxed(b + 0x824),
		readl_relaxed(b + 0x7F8));

	pr_info("r11s-cprdump: %s target_quot[0..7]=", c->name);
	for (i = 0; i < 8; i++)
		pr_cont(" %04x", readl_relaxed(b + 0x840 + 4 * i));
	pr_cont("\n");

	pr_info("r11s-cprdump: %s target_quot[8..15]=", c->name);
	for (i = 8; i < 16; i++)
		pr_cont(" %04x", readl_relaxed(b + 0x840 + 4 * i));
	pr_cont("\n");

	iounmap(b);
}

static void r11s_cpr_dump(void)
{
	int i;
	void __iomem *probe;
	u32 v;

	/* step 1: single read on apc0 to prove the block is accessible */
	probe = ioremap(0x179c8000UL, 0x4000);
	if (probe) {
		v = readl_relaxed(probe + 0x004);
		pr_info("r11s-cpr2: STEP1 apc0 CPR_CTL=%08x (readable)\n", v);
		iounmap(probe);
	}

	for (i = 0; i < ARRAY_SIZE(cprs); i++)
		dump_cpr(&cprs[i]);

	if (apm) {
		pr_info("r11s-cprdump: apm[0x00..0x20]:");
		for (i = 0; i <= 0x20; i += 4)
			pr_cont(" %08x", readl_relaxed(apm + i));
		pr_cont("\n");
	}

	if (saw) {
		pr_info("r11s-cprdump: saw[0xc00..0xc30]:");
		for (i = 0xc00; i <= 0xc30; i += 4)
			pr_cont(" %08x", readl_relaxed(saw + i));
		pr_cont("\n");
	}

	if (efuse) {
		pr_info("r11s-cprdump: efuse[0x00..0x3c]:");
		for (i = 0; i <= 0x3c; i += 4)
			pr_cont(" %08x", readl_relaxed(efuse + i));
		pr_cont("\n");
		pr_info("r11s-cprdump: efuse[0x80..0xbc]:");
		for (i = 0x80; i <= 0xbc; i += 4)
			pr_cont(" %08x", readl_relaxed(efuse + i));
		pr_cont("\n");
	}
}

static unsigned long dump_trigger;
static int dump_set(const char *val, const struct kernel_param *kp)
{
	r11s_cpr_dump();
	return 0;
}
static const struct kernel_param_ops dump_ops = {
	.set = dump_set,
	.get = param_get_ulong,
};
module_param_cb(dump, &dump_ops, &dump_trigger, 0644);
MODULE_PARM_DESC(dump, "write anything to dump the CPRh/APM/SAW/efuse state");

static int __init r11s_cprdump_init(void)
{
	apm = ioremap(APCS_APM_BASE, 0x100);
	saw = ioremap(APCS_SAW_BASE, 0x1000);
	efuse = ioremap(EFUSE_BASE, 0x100);
	if (!apm || !saw || !efuse)
		pr_warn("r11s-cprdump: partial ioremap failure\n");
	pr_info("r11s-cprdump: loaded (read-only)\n");
	r11s_enable_rbcpr_clock();
	r11s_cpr_dump();
	return 0;
}

static void __exit r11s_cprdump_exit(void)
{
	if (rbcpr_clk) {
		clk_disable_unprepare(rbcpr_clk);
		clk_put(rbcpr_clk);
		rbcpr_clk = NULL;
	}
	if (apm)
		iounmap(apm);
	if (saw)
		iounmap(saw);
	if (efuse)
		iounmap(efuse);
}

module_init(r11s_cprdump_init);
module_exit(r11s_cprdump_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OPPO R11s SDM660 CPRh read-only reconnaissance");
