// SPDX-License-Identifier: GPL-2.0
/* r11s_cprrd - staged probe: which CPRh/efuse access series is fatal? */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/io.h>
#include <linux/delay.h>
#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/of.h>
#include <linux/of_clk.h>

#define R11S_GCC_HMSS_RBCPR_CLK	59

static struct clk *clk;

static int __init r11s_cprrd_init(void)
{
	struct device_node *gcc_np;
	struct of_phandle_args args = { 0 };
	void __iomem *b, *ef;
	u32 v;

	pr_info("r11s-cprrd: A start\n");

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
	pr_info("r11s-cprrd: B clock enabled\n");

	b = ioremap(0x179c8000UL, 0x4000);
	if (!b)
		return -ENOMEM;
	pr_info("r11s-cprrd: C ioremap ok, about to read CPR_CTL\n");

	v = readl_relaxed(b + 0x004);
	pr_info("r11s-cprrd: D CPR_CTL=%08x\n", v);

	v = readl_relaxed(b + 0x008);
	pr_info("r11s-cprrd: E CPR_STATUS=%08x\n", v);

	v = readl_relaxed(b + 0x3000);
	pr_info("r11s-cprrd: F HW_CLOSED_LOOP=%08x\n", v);

	v = readl_relaxed(b + 0x840);
	pr_info("r11s-cprrd: G TARGET_QUOT0=%08x\n", v);

	ef = ioremap(0x00784000UL, 0x1000);
	if (ef) {
		pr_info("r11s-cprrd: H efuse ioremap ok\n");
		v = readl_relaxed(ef);
		pr_info("r11s-cprrd: I efuse[0]=%08x\n", v);
		iounmap(ef);
	}

	pr_info("r11s-cprrd: J all reads done, leaving clock on\n");
	return 0;
}

static void __exit r11s_cprrd_exit(void)
{
	if (clk && !IS_ERR(clk)) {
		clk_disable_unprepare(clk);
		clk_put(clk);
	}
}

module_init(r11s_cprrd_init);
module_exit(r11s_cprrd_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OPPO R11s CPRh staged read probe");
