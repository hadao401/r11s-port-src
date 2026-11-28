// SPDX-License-Identifier: GPL-2.0
/*
 * r11s_apm - read-only peek at the SDM660 APCS APM (Adaptive Power
 * Management) and L2 SAW status blocks of the OPPO R11s.
 *
 * These are the blocks the OSM sequencer uses to drive the CPU rail:
 *   APM             @ 0x179d0000  (vendor: qcom,apm-mode-ctl  = 0x179d0004 0x179d0010
 *                                  vendor: qcom,apm-ctrl-status= 0x179d000c 0x179d0018)
 *   APCLUS0_L2_SAW  @ 0x17912c18  (vendor: qcom,cpr-panic-reg-addr-list
 *                                  "APCLUS0_L2_SAW4_PMIC_STS")
 *
 * Nothing is written here.  The APCS is always-on and already accessed by the
 * OSM driver, so plain reads are safe.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/io.h>
#include <linux/init.h>

#define APM_BASE	0x179d0000UL
#define APM_SIZE	0x100UL
#define L2_SAW_BASE	0x17912000UL
#define L2_SAW_SIZE	0x1000UL

static void __iomem *apm, *l2saw;

static void r11s_apm_dump(void)
{
	int i;

	if (apm) {
		pr_info("r11s-apm: APM 0x00..0x1c:");
		for (i = 0; i <= 0x1c; i += 4)
			pr_cont(" %02x=%08x", i, readl_relaxed(apm + i));
		pr_cont("\n");
		pr_info("r11s-apm: APM 0x20..0x3c:");
		for (i = 0x20; i <= 0x3c; i += 4)
			pr_cont(" %02x=%08x", i, readl_relaxed(apm + i));
		pr_cont("\n");
	}

	if (l2saw) {
		pr_info("r11s-apm: L2_SAW 0xc00..0xc1c:");
		for (i = 0xc00; i <= 0xc1c; i += 4)
			pr_cont(" %03x=%08x", i, readl_relaxed(l2saw + i));
		pr_cont("\n");
		pr_info("r11s-apm: L2_SAW 0xc20..0xc3c:");
		for (i = 0xc20; i <= 0xc3c; i += 4)
			pr_cont(" %03x=%08x", i, readl_relaxed(l2saw + i));
		pr_cont("\n");
	}
}

static unsigned long dump_trigger;
static int dump_set(const char *val, const struct kernel_param *kp)
{
	r11s_apm_dump();
	return 0;
}
static const struct kernel_param_ops dump_ops = {
	.set = dump_set,
	.get = param_get_ulong,
};
module_param_cb(dump, &dump_ops, &dump_trigger, 0644);
MODULE_PARM_DESC(dump, "write anything to dump the APM / L2 SAW state");

static int __init r11s_apm_init(void)
{
	pr_info("r11s-apm: loaded (read-only)\n");

	apm = ioremap(APM_BASE, APM_SIZE);
	pr_info("r11s-apm: APM ioremap %s, first word=%08x\n",
		apm ? "ok" : "FAILED", apm ? readl_relaxed(apm) : 0);

	l2saw = ioremap(L2_SAW_BASE, L2_SAW_SIZE);
	pr_info("r11s-apm: L2 SAW ioremap %s\n", l2saw ? "ok" : "FAILED");

	r11s_apm_dump();
	return 0;
}

static void __exit r11s_apm_exit(void)
{
	if (apm)
		iounmap(apm);
	if (l2saw)
		iounmap(l2saw);
}

module_init(r11s_apm_init);
module_exit(r11s_apm_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OPPO R11s SDM660 APM / L2 SAW read-only peek");
