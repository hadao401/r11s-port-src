// SPDX-License-Identifier: GPL-2.0
/*
 * r11s_pmicrd - read the PM660 SMPS configuration of the CPU rails.
 *
 * The APCS SAW3 blocks show vctl=0/pmic_sts=0, i.e. nothing is driving the
 * CPU rails through the SPM, so the PMIC's own SPMI setpoint *is* the rail
 * voltage.  s1/s2/s3 are not RPM resources (see msm-pm660-rpm-regulator.dtsi)
 * and the APM is idle, which makes them the APC0/APC1/CX rails.
 *
 * Read-only.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/device.h>
#include <linux/regmap.h>
#include <linux/init.h>
#include <linux/platform_device.h>

#define PMIC_REGULATORS_DEV	"800f000.spmi:pmic@1:regulators"

static const struct {
	const char *name;
	unsigned int base;
} smps[] = {
	{ "s1", 0x1400 },
	{ "s2", 0x1700 },
	{ "s3", 0x1a00 },
	{ "s4", 0x1d00 },
};

static void r11s_pmic_read(void)
{
	struct device *dev;
	struct regmap *map;
	int i;

	dev = bus_find_device_by_name(&platform_bus_type, NULL,
				      PMIC_REGULATORS_DEV);
	if (!dev) {
		pr_err("r11s-pmicrd: %s not found\n", PMIC_REGULATORS_DEV);
		return;
	}
	map = dev_get_regmap(dev->parent, NULL);
	put_device(dev);
	if (!map) {
		pr_err("r11s-pmicrd: no regmap on pmic device\n");
		return;
	}

	for (i = 0; i < ARRAY_SIZE(smps); i++) {
		unsigned int type = 0, subtype = 0, range = 0, vset = 0;
		unsigned int mode1 = 0, mode2 = 0, en = 0, status = 0;

		regmap_read(map, smps[i].base + 0x04, &type);
		regmap_read(map, smps[i].base + 0x05, &subtype);
		regmap_read(map, smps[i].base + 0x40, &range);
		regmap_read(map, smps[i].base + 0x41, &vset);
		regmap_read(map, smps[i].base + 0x44, &mode1);
		regmap_read(map, smps[i].base + 0x45, &mode2);
		regmap_read(map, smps[i].base + 0x46, &en);
		regmap_read(map, smps[i].base + 0x08, &status);

		pr_info("r11s-pmicrd: %s base=0x%04x type=%02x subtype=%02x range=%02x vset=%02x mode1=%02x mode2=%02x en=%02x sts=%02x\n",
			smps[i].name, smps[i].base, type, subtype, range, vset,
			mode1, mode2, en, status);
	}
}

static int __init r11s_pmicrd_init(void)
{
	pr_info("r11s-pmicrd: loaded (read-only)\n");
	r11s_pmic_read();
	return 0;
}

static void __exit r11s_pmicrd_exit(void)
{
}

module_init(r11s_pmicrd_init);
module_exit(r11s_pmicrd_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OPPO R11s PM660 CPU rail SMPS readout");
