// SPDX-License-Identifier: GPL-2.0
/*
 * r11s_cprclk - minimal experiment: enable the CPRh core clock and touch
 * nothing else, to find out whether clocking the CPRh block alone is what
 * destabilised the system (see wifi-port/CPRH-PORTING.md).
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/of.h>
#include <linux/of_clk.h>
#include <linux/delay.h>

#define R11S_GCC_HMSS_RBCPR_CLK		59

static int __init r11s_cprclk_init(void)
{
	struct device_node *gcc_np;
	struct of_phandle_args args = { 0 };
	struct clk *clk;
	int rc;

	pr_info("r11s-cprclk: start\n");

	gcc_np = of_find_compatible_node(NULL, NULL, "qcom,gcc-sdm660");
	if (!gcc_np)
		return -ENODEV;
	args.np = gcc_np;
	args.args_count = 1;
	args.args[0] = R11S_GCC_HMSS_RBCPR_CLK;
	clk = of_clk_get_from_provider(&args);
	of_node_put(gcc_np);
	if (IS_ERR(clk))
		return PTR_ERR(clk);

	pr_info("r11s-cprclk: got clk rate=%lu, enabling...\n", clk_get_rate(clk));
	rc = clk_prepare_enable(clk);
	pr_info("r11s-cprclk: enable rc=%d, now rate=%lu\n", rc, clk_get_rate(clk));

	/* give the block time to come out of gating */
	msleep(50);
	pr_info("r11s-cprclk: survived 50ms with CPRh clocked, disabling\n");
	clk_disable_unprepare(clk);
	clk_put(clk);
	pr_info("r11s-cprclk: done\n");
	return 0;
}

static void __exit r11s_cprclk_exit(void)
{
}

module_init(r11s_cprclk_init);
module_exit(r11s_cprclk_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OPPO R11s CPRh clock experiment");
