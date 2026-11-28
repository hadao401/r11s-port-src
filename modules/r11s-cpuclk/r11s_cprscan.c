// SPDX-License-Identifier: GPL-2.0
/* r11s_cprscan - read-only scan of the apc0 CPRh window to find which
 * offsets are accessible from the non-secure world.  Each offset is
 * announced before it is read, so a bus abort pinpoints the boundary. */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/io.h>
#include <linux/delay.h>
#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/of.h>
#include <linux/of_clk.h>

#define R11S_GCC_HMSS_RBCPR_CLK	59
#define CPRH_BASE	0x179c8000UL

static int __init r11s_scan_init(void)
{
	struct of_phandle_args args = { 0 };
	struct device_node *gcc_np;
	struct clk *clk;
	void __iomem *b;
	unsigned int off;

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
	pr_info("r11s-cprscan: clock on, scanning apc0 CPRh\n");

	b = ioremap(CPRH_BASE, 0x4000);
	if (!b) {
		clk_disable_unprepare(clk);
		return -ENOMEM;
	}

	for (off = 0x100; off < 0x4000; off += 0x100) {
		pr_info("r11s-cprscan: read 0x%04x ...\n", off);
		pr_info("r11s-cprscan:   0x%04x = %08x\n", off,
			readl_relaxed(b + off));
	}
	pr_info("r11s-cprscan: scan complete, window fully readable\n");
	clk_disable_unprepare(clk);
	return 0;
}

static void __exit r11s_scan_exit(void)
{
}

module_init(r11s_scan_init);
module_exit(r11s_scan_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OPPO R11s CPRh accessibility scan (read-only)");
