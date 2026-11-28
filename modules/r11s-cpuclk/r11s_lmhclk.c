// SPDX-License-Identifier: GPL-2.0
/* r11s-lmhclk: dump the OSM functional clock RCG (APCS_COMMON_LMH_CMD_RCGR at
 * OSM+0x12c) plus the OSM cycle counter, to see whether the clock is really
 * running (root enable) or merely configured.  Read-only. */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/io.h>
#include <linux/delay.h>
#include <linux/init.h>

/* osm_clk_src lives in the "apcs_common" window, not in the OSM block */
#define APCS_COMMON	0x179d1000UL
#define RCG_OFF		0x12c
#define OSM_BASE	0x179c0000UL
#define CYCLE_CTRL	0x1F00
#define CYCLE_STS	0x1F04
#define WDOG_PC		0x1c74

static void __iomem *osm, *ac;

static void dump(const char *tag)
{
	u32 c0, c1;

	pr_info("r11s-lmhclk: %s apcs_common rcg cmd=%08x cfg=%08x m=%08x n=%08x d=%08x\n",
		tag, readl_relaxed(ac + RCG_OFF + 0x0), readl_relaxed(ac + RCG_OFF + 0x4),
		readl_relaxed(ac + RCG_OFF + 0x8), readl_relaxed(ac + RCG_OFF + 0xc),
		readl_relaxed(ac + RCG_OFF + 0x10));
	pr_info("r11s-lmhclk: %s cycle_ctrl=%08x\n", tag,
		readl_relaxed(osm + CYCLE_CTRL));
	c0 = readl_relaxed(osm + CYCLE_STS);
	msleep(20);
	c1 = readl_relaxed(osm + CYCLE_STS);
	pr_info("r11s-lmhclk: %s cycle_sts %u -> %u (delta=%d) wdog_pc=%u\n", tag,
		c0, c1, (int)(c1 - c0), readl_relaxed(osm + WDOG_PC));
}

static int __init r11s_lmhclk_init(void)
{
	osm = ioremap(OSM_BASE, 0x4000);
	ac = ioremap(APCS_COMMON, 0x1000);
	if (!osm || !ac)
		return -ENOMEM;
	pr_info("r11s-lmhclk: loaded (read-only)\n");
	dump("now");
	return 0;
}

static void __exit r11s_lmhclk_exit(void)
{
	if (osm)
		iounmap(osm);
	if (ac)
		iounmap(ac);
}

module_init(r11s_lmhclk_init);
module_exit(r11s_lmhclk_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OPPO R11s OSM functional clock dump");
