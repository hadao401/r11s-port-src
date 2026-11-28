// SPDX-License-Identifier: GPL-2.0
/*
 * r11s_saw3 - read the APCS SAW3 ("SPM") voltage-command registers of both
 * CPU clusters.  Register layout and semantics come from the SAW support
 * already present in drivers/regulator/qcom_spmi-regulator.c:
 *
 *   SAW3_SPM_STS 0x0C, SAW3_AVS_STS 0x10, SAW3_PMIC_STS 0x14,
 *   SAW3_RST 0x18, SAW3_VCTL 0x1C, SAW3_AVS_CTL 0x20, SAW3_AVS_LIMIT 0x24,
 *   SAW3_SPM_PMIC_DATA_3 0x4C, SAW3_VERSION 0xFD0
 *
 * The low byte of SAW3_PMIC_STS is the voltage-select value the PMIC is
 * currently running at; SAW3_VCTL carries the requested value.
 * Read-only.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/io.h>
#include <linux/init.h>

static const struct {
	const char *name;
	unsigned long base;
} saws[] = {
	{ "gold-l2",   0x17812000UL },
	{ "silver-l2", 0x17912000UL },
};

static void dump_saw(const char *name, void __iomem *b)
{
	pr_info("r11s-saw3: [%s] version=%08x id=%08x\n", name,
		readl_relaxed(b + 0xFD0), readl_relaxed(b + 0x04));
	pr_info("r11s-saw3: [%s] spm_sts=%08x avs_sts=%08x pmic_sts=%08x (vsel=%u)\n",
		name, readl_relaxed(b + 0x0C), readl_relaxed(b + 0x10),
		readl_relaxed(b + 0x14), readl_relaxed(b + 0x14) & 0xFF);
	pr_info("r11s-saw3: [%s] rst=%08x vctl=%08x (vsel=%u) avs_ctl=%08x avs_limit=%08x\n",
		name, readl_relaxed(b + 0x18), readl_relaxed(b + 0x1C),
		readl_relaxed(b + 0x1C) & 0xFF, readl_relaxed(b + 0x20),
		readl_relaxed(b + 0x24));
	pr_info("r11s-saw3: [%s] spm_sts2=%08x spm_pmic_data_3=%08x (vsel=%u) avs_dly=%08x hyst=%08x\n",
		name, readl_relaxed(b + 0x38), readl_relaxed(b + 0x4C),
		readl_relaxed(b + 0x4C) & 0xFF, readl_relaxed(b + 0x28),
		readl_relaxed(b + 0x2C));
}

static void r11s_saw3_dump(void)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(saws); i++) {
		void __iomem *b = ioremap(saws[i].base, 0x1000);

		if (!b) {
			pr_err("r11s-saw3: ioremap %s failed\n", saws[i].name);
			continue;
		}
		dump_saw(saws[i].name, b);
		iounmap(b);
	}
}

static int __init r11s_saw3_init(void)
{
	pr_info("r11s-saw3: loaded (read-only)\n");
	r11s_saw3_dump();
	return 0;
}

static void __exit r11s_saw3_exit(void)
{
}

module_init(r11s_saw3_init);
module_exit(r11s_saw3_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OPPO R11s APCS SAW3 voltage-command readout");
