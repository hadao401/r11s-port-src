// SPDX-License-Identifier: GPL-2.0
/*
 * r11s_adfreq - adaptive CPU frequency scaling for the OPPO R11s (SDM660).
 *
 * The CPU rail voltage cannot be changed from Linux on this device (see
 * wifi-port/CPRH-PORTING.md), so this module scales frequency only: the APCS
 * PLL multiplier is lowered when the system is idle and raised again under
 * load.  Dynamic power still scales with frequency, so this is where the
 * power savings come from.
 *
 * Frequency programming uses the protocol already validated by r11s_cpuclk:
 * write the APCS PLL L value, then trigger the APCS RCG update with 0x3 and
 * wait for 0x2.
 *
 * Cluster mapping on this board (verified via MPIDR/cpu_capacity):
 *   silver (little) = cpu0, cpu5, cpu6, cpu7   -> 0x17916000 / 0x17911050
 *   gold   (big)    = cpu1..cpu4               -> 0x17816000 / 0x17811050
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/io.h>
#include <linux/delay.h>
#include <linux/init.h>
#include <linux/timer.h>
#include <linux/kernel_stat.h>
#include <linux/jiffies.h>
#include <linux/timer.h>
#include <linux/ctype.h>
#include <linux/completion.h>
#include <linux/tick.h>
#include <linux/ktime.h>


#define PWR_RCG_BASE	0x17911000UL
#define PERF_RCG_BASE	0x17811000UL
#define PWR_PLL_BASE	0x17916000UL
#define PERF_PLL_BASE	0x17816000UL

#define L_MIN		0x10	/* 307.2 MHz */
#define L_SILVER_MAX	0x60	/* 1843.2 MHz */
#define L_GOLD_MAX	0x73	/* 2208.0 MHz */

struct r11s_cluster {
	const char *name;
	void __iomem *pll, *rcg;
	unsigned int max_l;
	unsigned int cur_l;
	unsigned int min_l;
	unsigned int pending, pend_count;
	unsigned long last_change;
};

static struct r11s_cluster silver = {
	.name = "silver",
	.max_l = L_SILVER_MAX,
	.min_l = L_MIN,
};

static struct r11s_cluster gold = {
	.name = "gold",
	.max_l = L_GOLD_MAX,
	.min_l = L_MIN,
};

static struct timer_list r11s_timer;

bool r11s_enabled = true;

static int r11s_set_l(struct r11s_cluster *c, unsigned int l);
static void r11s_boost(void);

static void r11s_boost(void)
{
	r11s_set_l(&silver, silver.max_l);
	r11s_set_l(&gold, gold.max_l);
	silver.last_change = jiffies;
	gold.last_change = jiffies;
}

module_param_named(r11s_enabled, r11s_enabled, bool, 0644);
MODULE_PARM_DESC(r11s_enabled, "enable adaptive frequency scaling");

static unsigned int sampling_ms = 20;
module_param(sampling_ms, uint, 0644);

static unsigned int up_threshold = 75;
module_param(up_threshold, uint, 0644);

static unsigned int down_threshold = 25;
module_param(down_threshold, uint, 0644);

static unsigned int up_confirm = 2;
module_param(up_confirm, uint, 0644);

static unsigned int down_confirm = 5;
module_param(down_confirm, uint, 0644);

static unsigned int hold_ms = 500;
module_param(hold_ms, uint, 0644);

static bool verbose;
module_param(verbose, bool, 0644);

static const unsigned int silver_mask[] = { 0, 5, 6, 7 };
static const unsigned int gold_mask[] = { 1, 2, 3, 4 };

/* ---- idle-time sampling: kcpustat[CPUTIME_IDLE] is not maintained in
 * NO_HZ idle, so use the tick's idle accounting plus wall-clock time. ---- */
#define MAX_CPUS 8
static u64 prev_idle_us[MAX_CPUS];
static u64 prev_wall_us;

static u64 cpu_idle_us(int cpu)
{
	return get_cpu_idle_time_us(cpu, NULL);
}

static unsigned int util_of(const unsigned int *mask, int n, u64 wall)
{
	unsigned int best = 0;
	int i;

	for (i = 0; i < n; i++) {
		int cpu = mask[i];
		u64 idle = cpu_idle_us(cpu);
		u64 d_idle = idle - prev_idle_us[cpu];
		unsigned int u;

		prev_idle_us[cpu] = idle;
		if (d_idle >= wall)
			continue;
		u = (unsigned int)((wall - d_idle) * 100 / wall);
		if (u > best)
			best = u;
	}
	return best;
}

static int r11s_set_l(struct r11s_cluster *c, unsigned int l)
{
	int i;

	if (!c->pll || !c->rcg)
		return -ENODEV;
	if (l == c->cur_l)
		return 0;

	writel_relaxed(l, c->pll + 0x04);
	mb();
	writel_relaxed(0x3, c->rcg + 0x50);
	mb();
	for (i = 0; i < 1000; i++) {
		if ((readl_relaxed(c->rcg + 0x50) & 0x3) == 0x2)
			break;
		udelay(1);
	}
	/* Always mirror what the hardware actually took: the RCG update can
	 * occasionally time out while the PLL L value has already landed, and a
	 * stale cache would then fight the governor. */
	c->cur_l = readl_relaxed(c->pll + 0x04) & 0xff;
	if (i >= 1000)
		return -ETIMEDOUT;

	if (verbose)
		pr_info("r11s-adfreq: %s -> L=0x%x (%u MHz)\n", c->name, l,
			(unsigned int)(19200 * l / 1000));
	return 0;
}

/* pick the ladder step that best matches the requested utilisation */

static unsigned int ladder_l(struct r11s_cluster *c, unsigned int util)
{
	const unsigned int steps = 4;		/* 5 levels between min and max */
	unsigned int span = c->max_l - c->min_l;
	unsigned int lvl;

	if (util >= 100)
		return c->max_l;

	/* 0..steps inclusive, evenly spread over [min_l, max_l] */
	lvl = div_u64(util * (steps + 1), 100);
	if (lvl > steps)
		lvl = steps;

	return c->min_l + div_u64(span * lvl, steps);
}

static void r11s_scale(struct r11s_cluster *c, unsigned int util)
{
	unsigned int target = ladder_l(c, util);
	unsigned long now = jiffies;

	/* Re-sync with the hardware every sample: other code (e.g. the
	 * r11s_cpuclk module parameters) may have changed the PLL behind our
	 * back, and a stale cache would then keep the governor from acting. */
	if (c->pll)
		c->cur_l = readl_relaxed(c->pll + 0x04) & 0xff;

	if (target == c->cur_l) {
		c->pending = 0;
		c->pend_count = 0;
		return;
	}

	if (target != c->pending) {
		c->pending = target;
		c->pend_count = 1;
		return;
	}

	if (++c->pend_count < 2)
		return;

	/* Raising is allowed immediately; lowering waits for hold_ms so that
	 * the governor cannot oscillate (faster clock -> lower utilisation ->
	 * lower clock -> ...). */
	if (target < c->cur_l &&
	    time_before(now, c->last_change + msecs_to_jiffies(hold_ms)))
		return;

	c->pending = 0;
	c->pend_count = 0;
	if (r11s_set_l(c, target) == 0)
		c->last_change = now;
}

static unsigned long dump_trigger;
static int dump_set(const char *val, const struct kernel_param *kp)
{
	pr_info("r11s-adfreq: status silver L=0x%x (%u MHz) gold L=0x%x (%u MHz) enabled=%d\n",
		silver.cur_l, (unsigned int)(19200 * silver.cur_l / 1000),
		gold.cur_l, (unsigned int)(19200 * gold.cur_l / 1000),
		r11s_enabled);
	return 0;
}
static const struct kernel_param_ops dump_ops = {
	.set = dump_set,
	.get = param_get_ulong,
};
module_param_cb(dump, &dump_ops, &dump_trigger, 0644);
MODULE_PARM_DESC(dump, "write anything to log the current scaling state");

static void r11s_tick(struct timer_list *t)
{
	unsigned int sutil, gutil;
	u64 now, wall;

	if (!r11s_enabled)
		goto rearm;

	/* both clusters must use the same wall-clock baseline */
	now = ktime_get_ns() / 1000;
	wall = now - prev_wall_us;
	prev_wall_us = now;
	if (!wall)
		goto rearm;

	sutil = util_of(silver_mask, ARRAY_SIZE(silver_mask), wall);
	gutil = util_of(gold_mask, ARRAY_SIZE(gold_mask), wall);

	r11s_scale(&silver, sutil);
	r11s_scale(&gold, gutil);

	if (verbose)
		pr_info("r11s-adfreq: util silver=%u%% gold=%u%%\n", sutil, gutil);

rearm:
	mod_timer(&r11s_timer, jiffies + msecs_to_jiffies(sampling_ms));
}

static int __init r11s_adfreq_init(void)
{
	silver.pll = ioremap(PWR_PLL_BASE, 0x100);
	silver.rcg = ioremap(PWR_RCG_BASE, 0x100);
	gold.pll = ioremap(PERF_PLL_BASE, 0x100);
	gold.rcg = ioremap(PERF_RCG_BASE, 0x100);

	if (!silver.pll || !silver.rcg || !gold.pll || !gold.rcg) {
		pr_err("r11s-adfreq: ioremap failed\n");
		return -ENOMEM;
	}

	/* current L as programmed at boot by r11s_cpuclk */
	silver.cur_l = readl_relaxed(silver.pll + 0x04) & 0xff;
	gold.cur_l = readl_relaxed(gold.pll + 0x04) & 0xff;

	pr_info("r11s-adfreq: loaded, silver L=0x%x gold L=0x%x, sample=%ums up=%u%%/%u down=%u%%/%u\n",
		silver.cur_l, gold.cur_l, sampling_ms, up_threshold, up_confirm,
		down_threshold, down_confirm);

	prev_wall_us = ktime_get_ns() / 1000;
	timer_setup(&r11s_timer, r11s_tick, 0);
	mod_timer(&r11s_timer, jiffies + msecs_to_jiffies(sampling_ms));
	return 0;
}

static void __exit r11s_adfreq_exit(void)
{
	timer_delete_sync(&r11s_timer);
	iounmap(silver.pll);
	iounmap(silver.rcg);
	iounmap(gold.pll);
	iounmap(gold.rcg);
	pr_info("r11s-adfreq: unloaded\n");
}

module_init(r11s_adfreq_init);
module_exit(r11s_adfreq_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OPPO R11s SDM660 adaptive CPU frequency scaling");
