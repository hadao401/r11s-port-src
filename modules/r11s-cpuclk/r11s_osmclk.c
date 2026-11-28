// SPDX-License-Identifier: GPL-2.0
/*
 * r11s_osmclk - hypothesis test: the OSM/DVM bus clock (GCC_HMSS_DVM_BUS_CLK)
 * is never enabled by any mainline consumer, which could be why the OSM state
 * machine never executes a transition (its cycle counter stays 0).
 *
 * Read-only apart from enabling that one clock.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/io.h>
#include <linux/delay.h>
#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/of.h>
#include <linux/of_clk.h>
#include <linux/init.h>

#define R11S_GCC_HMSS_DVM_BUS_CLK	58

#define OSM_BASE		0x179c0000UL
#define OSM_CYCLE_CNT_STS	0x1F04
#define OSM_WDOG_PC		0x1c74
#define OSM_SAW4_PMIC_STS	0x1C18	/* within the silver-l2 SAW, offset for ref */

static void __iomem *osm;

static void dump_counts(const char *tag)
{
	pr_info("r11s-osmclk: %s osm[ccount]=%08x wdog_pc=%u\n", tag,
		readl_relaxed(osm + OSM_CYCLE_CNT_STS),
		readl_relaxed(osm + OSM_WDOG_PC));
}

static int __init r11s_osmclk_init(void)
{
	struct of_phandle_args args = { 0 };
	struct device_node *gcc_np;
	struct clk *clk;
	int rc;

	osm = ioremap(OSM_BASE, 0x4000);
	if (!osm)
		return -ENOMEM;

	dump_counts("before-dvm-clock");

	gcc_np = of_find_compatible_node(NULL, NULL, "qcom,gcc-sdm660");
	if (!gcc_np)
		return -ENODEV;
	args.np = gcc_np;
	args.args_count = 1;
	args.args[0] = R11S_GCC_HMSS_DVM_BUS_CLK;
	clk = of_clk_get_from_provider(&args);
	of_node_put(gcc_np);
	if (IS_ERR(clk)) {
		pr_err("r11s-osmclk: clk lookup failed %ld\n", PTR_ERR(clk));
		return PTR_ERR(clk);
	}

	pr_info("r11s-osmclk: dvm_bus rate=%lu enabling\n", clk_get_rate(clk));
	rc = clk_prepare_enable(clk);
	pr_info("r11s-osmclk: enable rc=%d rate=%lu\n", rc, clk_get_rate(clk));

	dump_counts("after-dvm-clock-0ms");
	msleep(100);
	dump_counts("after-dvm-clock-100ms");
	msleep(900);
	dump_counts("after-dvm-clock-1000ms");
	return 0;
}

static void __exit r11s_osmclk_exit(void)
{
	if (osm)
		iounmap(osm);
}

module_init(r11s_osmclk_init);
module_exit(r11s_osmclk_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OPPO R11s OSM/DVM clock hypothesis test");
