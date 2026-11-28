// SPDX-License-Identifier: GPL-2.0
/* r11s_cprcorner - is the CPRh corner register block (0x3000/0x3A00)
 * reachable from the non-secure world?  Read-only, one announced access
 * at a time so an abort pins down the failing offset. */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/io.h>
#include <linux/delay.h>
#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/of.h>
#include <linux/of_clk.h>

#define R11S_GCC_HMSS_RBCPR_CLK	59
#define CPRH_GOLD	0x179c8000UL

static int __init r11s_corner_init(void)
{
	struct of_phandle_args args = { 0 };
	struct device_node *gcc_np;
	struct clk *clk;
	void __iomem *b;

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
	clk_prepare_enable(clk);

	b = ioremap(CPRH_GOLD, 0x4000);
	if (!b) {
		clk_disable_unprepare(clk);
		return -ENOMEM;
	}

	/* implemented low-range blocks that we expect to exist */
	pr_info("r11s-corner: read 0x0800 (CONT_CMD)\n");
	pr_info("r11s-corner:   0x0800 = %08x\n", readl_relaxed(b + 0x800));

	pr_info("r11s-corner: read 0x0840 (TARGET_QUOT0)\n");
	pr_info("r11s-corner:   0x0840 = %08x\n", readl_relaxed(b + 0x840));

	/* the corner register block used for per-corner voltage */
	pr_info("r11s-corner: read 0x3000 (HW_CLOSED_LOOP)\n");
	pr_info("r11s-corner:   0x3000 = %08x\n", readl_relaxed(b + 0x3000));

	pr_info("r11s-corner: read 0x3a00 (CORNER0)\n");
	pr_info("r11s-corner:   0x3a00 = %08x\n", readl_relaxed(b + 0x3a00));

	pr_info("r11s-corner: all corner-block reads succeeded\n");
	clk_disable_unprepare(clk);
	return 0;
}

static void __exit r11s_corner_exit(void)
{
}

module_init(r11s_corner_init);
module_exit(r11s_corner_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OPPO R11s CPRh corner-block accessibility probe");
