// SPDX-License-Identifier: GPL-2.0
/*
 * r11s_cpuclk - inspect and statically program the SDM660 APCS CPU clock
 * chain of the OPPO R11s, without the OSM state machine (which this port
 * cannot drive, see wifi-port/CPUFREQ-PORTING.md appendix B).
 *
 * The silver cluster is programmed by the bootloader and runs at its APCS
 * PLL rate; the gold cluster is left on the 600 MHz GPLL source.  This
 * module dumps both chains and can copy the working divider configuration
 * of the silver cluster onto the gold cluster with a chosen PLL L value.
 *
 * ioremap/readl/writel only, no kernel symbols with layout dependencies,
 * so it loads against any 7.2.3-sdm660-Nan5heng kernel.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/io.h>
#include <linux/delay.h>
#include <linux/init.h>

#define PWR_RCG_BASE	0x17911000UL
#define PERF_RCG_BASE	0x17811000UL
#define PWR_PLL_BASE	0x17916000UL
#define PERF_PLL_BASE	0x17816000UL

static void __iomem *pwr_rcg, *perf_rcg, *pwr_pll, *perf_pll;

/* module_param setters run *before* module_init, so the mapping has to be
 * created lazily from whichever entry point runs first. */
static int r11s_map(void)
{
	if (pwr_rcg && perf_rcg && pwr_pll && perf_pll)
		return 0;

	if (!pwr_rcg)
		pwr_rcg = ioremap(PWR_RCG_BASE, 0x100);
	if (!perf_rcg)
		perf_rcg = ioremap(PERF_RCG_BASE, 0x100);
	if (!pwr_pll)
		pwr_pll = ioremap(PWR_PLL_BASE, 0x100);
	if (!perf_pll)
		perf_pll = ioremap(PERF_PLL_BASE, 0x100);

	if (!pwr_rcg || !perf_rcg || !pwr_pll || !perf_pll) {
		pr_err("r11s-cpuclk: ioremap failed\n");
		return -ENOMEM;
	}
	return 0;
}

static void r11s_dump(void)
{
	pr_info("r11s-cpuclk: silver rcg cmd=%08x cfg=%08x m=%08x n=%08x d=%08x\n",
		readl_relaxed(pwr_rcg + 0x50), readl_relaxed(pwr_rcg + 0x54),
		readl_relaxed(pwr_rcg + 0x58), readl_relaxed(pwr_rcg + 0x5c),
		readl_relaxed(pwr_rcg + 0x60));
	pr_info("r11s-cpuclk: gold   rcg cmd=%08x cfg=%08x m=%08x n=%08x d=%08x\n",
		readl_relaxed(perf_rcg + 0x50), readl_relaxed(perf_rcg + 0x54),
		readl_relaxed(perf_rcg + 0x58), readl_relaxed(perf_rcg + 0x5c),
		readl_relaxed(perf_rcg + 0x60));
	pr_info("r11s-cpuclk: silver pll mode=%08x L=%08x a=%08x u=%08x c=%08x %08x t=%08x %08x p=%08x %08x %08x s=%08x\n",
		readl_relaxed(pwr_pll + 0x00), readl_relaxed(pwr_pll + 0x04),
		readl_relaxed(pwr_pll + 0x08), readl_relaxed(pwr_pll + 0x0c),
		readl_relaxed(pwr_pll + 0x10), readl_relaxed(pwr_pll + 0x14),
		readl_relaxed(pwr_pll + 0x18), readl_relaxed(pwr_pll + 0x1c),
		readl_relaxed(pwr_pll + 0x20), readl_relaxed(pwr_pll + 0x24),
		readl_relaxed(pwr_pll + 0x28), readl_relaxed(pwr_pll + 0x2c));
	pr_info("r11s-cpuclk: gold   pll mode=%08x L=%08x a=%08x u=%08x c=%08x %08x t=%08x %08x p=%08x %08x %08x s=%08x\n",
		readl_relaxed(perf_pll + 0x00), readl_relaxed(perf_pll + 0x04),
		readl_relaxed(perf_pll + 0x08), readl_relaxed(perf_pll + 0x0c),
		readl_relaxed(perf_pll + 0x10), readl_relaxed(perf_pll + 0x14),
		readl_relaxed(perf_pll + 0x18), readl_relaxed(perf_pll + 0x1c),
		readl_relaxed(perf_pll + 0x20), readl_relaxed(perf_pll + 0x24),
		readl_relaxed(perf_pll + 0x28), readl_relaxed(perf_pll + 0x2c));
}

static int r11s_program_gold(unsigned int src_sel, unsigned int l_val)
{
	u32 cfg, m, n, d;
	int i;

	/* divider configuration comes from the cluster that already works */
	m = readl_relaxed(pwr_rcg + 0x58);
	n = readl_relaxed(pwr_rcg + 0x5c);
	d = readl_relaxed(pwr_rcg + 0x60);
	cfg = readl_relaxed(pwr_rcg + 0x54);
	cfg = (cfg & ~(0x7u << 8)) | ((src_sel & 0x7u) << 8);

	pr_info("r11s-cpuclk: gold <- src_sel=%u L=0x%x (silver cfg=%08x m=%x n=%x d=%x)\n",
		src_sel, l_val, cfg, m, n, d);

	/* APCS PLL: only the L multiplier changes */
	writel_relaxed(l_val, perf_pll + 0x04);

	/* APCS RCG: M/N/D and CFG_RCGR, then the vendor's GFMUX update
	 * protocol: write 0x3 (RCG_UPDATE) to CMD_RCGR and wait until it
	 * reads back 0x2 (RCG_UPDATE_SUCCESS).
	 */
	writel_relaxed(m, perf_rcg + 0x58);
	writel_relaxed(n, perf_rcg + 0x5c);
	writel_relaxed(d, perf_rcg + 0x60);
	writel_relaxed(cfg, perf_rcg + 0x54);
	mb();
	writel_relaxed(0x3, perf_rcg + 0x50);
	mb();
	for (i = 0; i < 1000; i++) {
		if ((readl_relaxed(perf_rcg + 0x50) & 0x3) == 0x2)
			break;
		udelay(1);
	}
	pr_info("r11s-cpuclk: rcg update polls=%d cmd=%08x\n", i,
		readl_relaxed(perf_rcg + 0x50));
	if (i >= 1000)
		return -ETIMEDOUT;

	pr_info("r11s-cpuclk: gold now cmd=%08x cfg=%08x m=%08x n=%08x d=%08x L=%08x\n",
		readl_relaxed(perf_rcg + 0x50), readl_relaxed(perf_rcg + 0x54),
		readl_relaxed(perf_rcg + 0x58), readl_relaxed(perf_rcg + 0x5c),
		readl_relaxed(perf_rcg + 0x60), readl_relaxed(perf_pll + 0x04));
	return 0;
}

/* Program the silver (pwrcl) cluster's APCS PLL L value.  Its RCG already
 * selects the APCS PLL, so only the PLL multiplier plus the RCG update are
 * needed.  This runs on the boot cluster: a failure would panic-reboot, which
 * is harmless because nothing is written to storage.
 */
static int r11s_program_silver(unsigned int l_val)
{
	int i;

	if (!pwr_rcg || !pwr_pll)
		return -ENODEV;

	pr_info("r11s-cpuclk: silver <- L=0x%x\n", l_val);
	writel_relaxed(l_val, pwr_pll + 0x04);
	mb();
	writel_relaxed(0x3, pwr_rcg + 0x50);
	mb();
	for (i = 0; i < 1000; i++) {
		if ((readl_relaxed(pwr_rcg + 0x50) & 0x3) == 0x2)
			break;
		udelay(1);
	}
	pr_info("r11s-cpuclk: silver polls=%d cmd=%08x L=%08x cfg=%08x\n",
		i, readl_relaxed(pwr_rcg + 0x50),
		readl_relaxed(pwr_pll + 0x04), readl_relaxed(pwr_rcg + 0x54));
	return i >= 1000 ? -ETIMEDOUT : 0;
}

static unsigned long r11s_l_silver;
static int r11s_l2_set(const char *val, const struct kernel_param *kp)
{
	unsigned int l;
	int rc = kstrtouint(val, 0, &l);

	if (rc)
		return rc;
	if (!l)
		return 0;
	rc = r11s_map();
	if (rc)
		return rc;
	r11s_l_silver = l;
	return r11s_program_silver(l);
}
static const struct kernel_param_ops r11s_l2_ops = {
	.set = r11s_l2_set,
	.get = param_get_ulong,
};
module_param_cb(l2, &r11s_l2_ops, &r11s_l_silver, 0644);
MODULE_PARM_DESC(l2, "PLL L multiplier for the silver cluster (19.2*L MHz)");

static int r11s_src = -1;
module_param(r11s_src, int, 0644);
MODULE_PARM_DESC(r11s_src, "gold RCG source select (-1 = copy silver's)");

static unsigned long r11s_dump_trigger;
static int r11s_dump_set(const char *val, const struct kernel_param *kp)
{
	int rc = r11s_map();

	if (rc)
		return rc;
	r11s_dump();
	return 0;
}
static const struct kernel_param_ops r11s_dump_ops = {
	.set = r11s_dump_set,
	.get = param_get_ulong,
};
module_param_cb(dump, &r11s_dump_ops, &r11s_dump_trigger, 0644);
MODULE_PARM_DESC(dump, "write anything to dump the APCS clock chains");

static unsigned long r11s_l;
static int r11s_l_set(const char *val, const struct kernel_param *kp)
{
	unsigned int src, l;
	int rc;

	rc = kstrtouint(val, 0, &l);
	if (rc)
		return rc;
	if (!l)
		return 0;
	rc = r11s_map();
	if (rc)
		return rc;
	src = (r11s_src >= 0) ? (unsigned int)r11s_src :
	      ((readl_relaxed(pwr_rcg + 0x54) >> 8) & 0x7);
	r11s_l = l;
	return r11s_program_gold(src, l);
}
static const struct kernel_param_ops r11s_l_ops = {
	.set = r11s_l_set,
	.get = param_get_ulong,
};
module_param_cb(l, &r11s_l_ops, &r11s_l, 0644);
MODULE_PARM_DESC(l, "PLL L multiplier to program on the gold cluster");

static int __init r11s_cpuclk_init(void)
{
	int rc = r11s_map();

	if (rc)
		return rc;
	pr_info("r11s-cpuclk: loaded (l=0x%lx)\n", r11s_l);
	r11s_dump();
	return 0;
}

static void __exit r11s_cpuclk_exit(void)
{
	iounmap(pwr_rcg);
	iounmap(perf_rcg);
	iounmap(pwr_pll);
	iounmap(perf_pll);
	pwr_rcg = perf_rcg = pwr_pll = perf_pll = NULL;
	pr_info("r11s-cpuclk: unloaded\n");
}

module_init(r11s_cpuclk_init);
module_exit(r11s_cpuclk_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OPPO R11s SDM660 APCS CPU clock static programmer");
