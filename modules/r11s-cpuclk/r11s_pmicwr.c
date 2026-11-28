// SPDX-License-Identifier: GPL-2.0
/*
 * r11s_pmicwr - controlled single-step experiment on the PM660 CPU rail
 * setpoint registers.  Writes vset+delta for ONE rail, then reads it back.
 * The delta is deliberately tiny so that any rail tolerates it electrically.
 *
 *   echo "2 2" > /sys/module/r11s_pmicwr/parameters/bump   # rail s2, +2 steps
 *   echo "2 -2" > ...                                      # restore
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/device.h>
#include <linux/regmap.h>
#include <linux/platform_device.h>
#include <linux/init.h>

#define PMIC_REGULATORS_DEV	"800f000.spmi:pmic@1:regulators"

static const unsigned int smps_base[] = { 0x1400, 0x1700, 0x1a00, 0x1d00 };

static struct regmap *r11s_pmic_map(void)
{
	struct device *dev;
	struct regmap *map;

	dev = bus_find_device_by_name(&platform_bus_type, NULL,
				      PMIC_REGULATORS_DEV);
	if (!dev)
		return NULL;
	map = dev_get_regmap(dev->parent, NULL);
	put_device(dev);
	return map;
}

static unsigned long bump_arg;
static int bump_set(const char *val, const struct kernel_param *kp)
{
	struct regmap *map;
	int rail = -1, delta = 0;
	unsigned int vset = 0, nv;
	int rc;

	if (sscanf(val, "%d %d", &rail, &delta) != 2)
		return -EINVAL;
	if (rail < 0 || rail >= ARRAY_SIZE(smps_base))
		return -EINVAL;
	if (delta < -16 || delta > 16)
		return -EINVAL;

	map = r11s_pmic_map();
	if (!map) {
		pr_err("r11s-pmicwr: pmic regmap not found\n");
		return -ENODEV;
	}

	rc = regmap_read(map, smps_base[rail] + 0x41, &vset);
	if (rc) {
		pr_err("r11s-pmicwr: read vset failed rc=%d\n", rc);
		return rc;
	}
	nv = (vset + delta > 0xff) ? 0xff : (unsigned int)((int)vset + delta);
	pr_info("r11s-pmicwr: rail s%d base=0x%04x vset %u -> %u\n",
		rail + 1, smps_base[rail], vset, nv);

	rc = regmap_write(map, smps_base[rail] + 0x41, nv);
	pr_info("r11s-pmicwr: write rc=%d\n", rc);
	if (!rc) {
		unsigned int rb = 0, range = 0;

		regmap_read(map, smps_base[rail] + 0x41, &rb);
		regmap_read(map, smps_base[rail] + 0x40, &range);
		pr_info("r11s-pmicwr: readback vset=%u range=0x%02x\n", rb, range);
	}
	return 0;
}
static const struct kernel_param_ops bump_ops = {
	.set = bump_set,
	.get = param_get_ulong,
};
module_param_cb(bump, &bump_ops, &bump_arg, 0644);
MODULE_PARM_DESC(bump, "\"<rail 0..3> <delta steps>\"");

static int __init r11s_pmicwr_init(void)
{
	pr_info("r11s-pmicwr: loaded\n");
	return 0;
}

static void __exit r11s_pmicwr_exit(void)
{
}

module_init(r11s_pmicwr_init);
module_exit(r11s_pmicwr_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OPPO R11s PM660 rail setpoint nudge experiment");
