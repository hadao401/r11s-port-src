// SPDX-License-Identifier: GPL-2.0
/*
 * r11s_sawrd - read-only dump of the APCS L2 SAW / APM blocks, looking for a
 * live CPU rail voltage readout.
 *
 * Mainline drivers/soc/qcom/spm.c places the SAW v4.1 AVS registers at
 * +0x904 (AVS_CTL) and +0x908 (AVS_LIMIT); the vendor panic register
 * "APCLUS0_L2_SAW4_PMIC_STS" is at 0x17912c18.  The vendor device tree names
 * APM registers at 0x179d0004/0x179d0010 (mode ctl) and 0x179d000c/0x179d0018
 * (ctrl status).
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/io.h>
#include <linux/init.h>

#define L2_SAW_BASE	0x17912000UL
#define APM_BASE	0x179d0000UL

static void __iomem *saw, *apm;

static void dump_block(const char *tag, void __iomem *b, unsigned int from,
		       unsigned int to, unsigned int step)
{
	unsigned int off;

	for (off = from; off <= to; off += step) {
		pr_info("r11s-sawrd: %s[0x%03x] = %08x\n", tag, off,
			readl_relaxed(b + off));
	}
}

static void r11s_saw_dump(void)
{
	if (saw) {
		dump_block("saw", saw, 0x000, 0x020, 0x10);
		dump_block("saw", saw, 0x900, 0x920, 0x4);
		dump_block("saw", saw, 0xc00, 0xc20, 0x4);
	}
	if (apm) {
		dump_block("apm", apm, 0x000, 0x040, 0x4);
		dump_block("apm", apm, 0x080, 0x0a0, 0x4);
	}
}

static unsigned long dump_trigger;
static int dump_set(const char *val, const struct kernel_param *kp)
{
	r11s_saw_dump();
	return 0;
}
static const struct kernel_param_ops dump_ops = {
	.set = dump_set,
	.get = param_get_ulong,
};
module_param_cb(dump, &dump_ops, &dump_trigger, 0644);
MODULE_PARM_DESC(dump, "write anything to re-dump SAW/APM");

static int __init r11s_sawrd_init(void)
{
	saw = ioremap(L2_SAW_BASE, 0x1000);
	apm = ioremap(APM_BASE, 0x100);
	pr_info("r11s-sawrd: loaded (read-only) saw=%s apm=%s\n",
		saw ? "ok" : "fail", apm ? "ok" : "fail");
	r11s_saw_dump();
	return 0;
}

static void __exit r11s_sawrd_exit(void)
{
	if (saw)
		iounmap(saw);
	if (apm)
		iounmap(apm);
}

module_init(r11s_sawrd_init);
module_exit(r11s_sawrd_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OPPO R11s APCS SAW/APM read-only dump");
