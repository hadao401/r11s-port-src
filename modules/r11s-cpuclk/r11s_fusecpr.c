// SPDX-License-Identifier: GPL-2.0
/*
 * r11s_fusecpr - decode the SDM660 CPRh (CPR3) calibration fuses of this
 * specific OPPO R11s.  Read-only: nothing but reads of the efuse region.
 *
 * The fuse layout, the reference voltages and the bit fields are taken
 * verbatim from the vendor driver drivers/regulator/cprh-kbss-regulator.c
 * (4.4 BSP, sdm660 tables) so that the numbers can be compared with the
 * vendor's device-tree tables.
 *
 * Fuse rows are 64 bit wide.  Each parameter is a list of (row, bit_start,
 * bit_end) segments concatenated little-endian into one value.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/io.h>
#include <linux/init.h>

#define EFUSE_BASE		0x00784000UL
#define EFUSE_SIZE		0x1000UL
#define BYTES_PER_FUSE_ROW	8

#define CLUSTERS		2	/* 0 = power/silver, 1 = perf/gold */
#define FUSE_CORNERS		5

struct fp {
	unsigned int row, bs, be;
};
#define FP(r, s, e)	{ .row = (r), .bs = (s), .be = (e) }

/* ---- bit fields (vendor table order: lowest corner first) ------------- */

static const struct fp fusing_rev_param[] = { FP(71, 28, 30), {} };
static const struct fp speed_bin_param[] = { FP(38, 29, 31), {} };

static const struct fp aging_quot_diff_param[CLUSTERS][2] = {
	[0] = { FP(68, 45, 52), {} },
	[1] = { FP(70, 34, 41), {} },
};

static const struct fp init_voltage_param[CLUSTERS][FUSE_CORNERS][2] = {
	[0] = {
		{ FP(67, 34, 39), {} },
		{ FP(67, 28, 33), {} },
		{ FP(71,  3,  8), {} },
		{ FP(67, 22, 27), {} },
		{ FP(67, 16, 21), {} },
	},
	[1] = {
		{ FP(69, 17, 22), {} },
		{ FP(69, 23, 28), {} },
		{ FP(69, 11, 16), {} },
		{ FP(69,  5, 10), {} },
		{ FP(70, 42, 47), {} },
	},
};

static const struct fp target_quot_param[CLUSTERS][FUSE_CORNERS][3] = {
	[0] = {
		{ FP(68, 12, 23), {} },
		{ FP(68,  0, 11), {} },
		{ FP(71,  9, 20), {} },
		{ FP(67, 52, 63), {} },
		{ FP(67, 40, 51), {} },
	},
	[1] = {
		{ FP(69, 53, 63), FP(70, 0, 0), {} },
		{ FP(70,  1, 12), {} },
		{ FP(69, 41, 52), {} },
		{ FP(69, 29, 40), {} },
		{ FP(70, 48, 59), {} },
	},
};

static const struct fp ro_sel_param[CLUSTERS][FUSE_CORNERS][3] = {
	[0] = {
		{ FP(67, 12, 15), {} },
		{ FP(67,  8, 11), {} },
		{ FP(65, 56, 59), {} },
		{ FP(67,  4,  7), {} },
		{ FP(67,  0,  3), {} },
	},
	[1] = {
		{ FP(68, 61, 63), FP(69, 0, 0), {} },
		{ FP(69,  1,  4), {} },
		{ FP(68, 57, 60), {} },
		{ FP(68, 53, 56), {} },
		{ FP(66, 14, 17), {} },
	},
};

static const struct fp quot_offset_param[CLUSTERS][FUSE_CORNERS][3] = {
	[0] = {
		{ {} },				/* corner 0: no fuse */
		{ FP(68, 38, 44), {} },
		{ FP(71, 21, 27), {} },
		{ FP(68, 31, 37), {} },
		{ FP(68, 24, 30), {} },
	},
	[1] = {
		{ {} },
		{ FP(70, 27, 33), {} },
		{ FP(70, 20, 26), {} },
		{ FP(70, 13, 19), {} },
		{ FP(70, 60, 63), FP(71, 0, 2), {} },
	},
};

/* open-loop reference voltage per fuse corner (vendor sdm660 table) */
static const int fuse_ref_volt[CLUSTERS][FUSE_CORNERS] = {
	[0] = { 644000, 724000, 788000, 868000, 1068000 },
	[1] = { 724000, 788000, 868000, 988000, 1068000 },
};

/* fuse corner -> operating point name, as in the vendor device tree */
static const char *cluster_name[CLUSTERS] = { "power/silver", "perf/gold" };

#define FUSE_STEP_VOLT		10000	/* 10 mV per LSB */
#define VOLTAGE_FUSE_SIZE	6

static u64 read_param(void __iomem *base, const struct fp *p)
{
	u64 v = 0;
	int total = 0;

	while (p->row || p->bs || p->be) {
		int bits = p->be - p->bs + 1;
		u64 row = readq_relaxed(base + p->row * BYTES_PER_FUSE_ROW);

		v |= ((row >> p->bs) & ((1ULL << bits) - 1)) << total;
		total += bits;
		p++;
	}
	return v;
}

static int open_loop_volt(int ref, u32 fuse)
{
	int sign = (fuse & (1 << (VOLTAGE_FUSE_SIZE - 1))) ? -1 : 1;
	int steps = fuse & ((1 << (VOLTAGE_FUSE_SIZE - 1)) - 1);

	return ref + sign * steps * FUSE_STEP_VOLT;
}

static void r11s_fuse_dump(void)
{
	void __iomem *base;
	u64 fusing_rev, speed_bin;
	int c, i;

	base = ioremap(EFUSE_BASE, EFUSE_SIZE);
	if (!base) {
		pr_err("r11s-fusecpr: ioremap failed\n");
		return;
	}

	fusing_rev = read_param(base, fusing_rev_param);
	speed_bin = read_param(base, speed_bin_param);
	pr_info("r11s-fusecpr: fusing_rev=%llu speed_bin=%llu fuse_combo=%llu\n",
		fusing_rev, speed_bin, fusing_rev + 8 * speed_bin);

	for (c = 0; c < CLUSTERS; c++) {
		u64 aging = read_param(base, aging_quot_diff_param[c]);
		int aging_diff = (aging & 0x80) ? -(int)(aging & 0x7f)
						: (int)aging;

		pr_info("r11s-fusecpr: [%s] aging_init_quot_diff raw=%llu decoded=%d\n",
			cluster_name[c], aging, aging_diff);

		for (i = 0; i < FUSE_CORNERS; i++) {
			u64 iv = read_param(base, init_voltage_param[c][i]);
			u64 tq = read_param(base, target_quot_param[c][i]);
			u64 ro = read_param(base, ro_sel_param[c][i]);
			u64 qo = read_param(base, quot_offset_param[c][i]);

			pr_info("r11s-fusecpr: [%s] corner%d ref=%duV init_volt raw=%llu -> %duV | target_quot=%llu ro_sel=%llu quot_offset=%llu\n",
				cluster_name[c], i, fuse_ref_volt[c][i], iv,
				open_loop_volt(fuse_ref_volt[c][i], (u32)iv),
				tq, ro, qo);
		}
	}

	/* raw rows that the fields above live in, for cross-checking */
	pr_info("r11s-fusecpr: fuse rows 65..71: %016llx %016llx %016llx %016llx %016llx %016llx %016llx\n",
		readq_relaxed(base + 65 * BYTES_PER_FUSE_ROW),
		readq_relaxed(base + 66 * BYTES_PER_FUSE_ROW),
		readq_relaxed(base + 67 * BYTES_PER_FUSE_ROW),
		readq_relaxed(base + 68 * BYTES_PER_FUSE_ROW),
		readq_relaxed(base + 69 * BYTES_PER_FUSE_ROW),
		readq_relaxed(base + 70 * BYTES_PER_FUSE_ROW),
		readq_relaxed(base + 71 * BYTES_PER_FUSE_ROW));

	iounmap(base);
}

static unsigned long dump_trigger;
static int dump_set(const char *val, const struct kernel_param *kp)
{
	r11s_fuse_dump();
	return 0;
}
static const struct kernel_param_ops dump_ops = {
	.set = dump_set,
	.get = param_get_ulong,
};
module_param_cb(dump, &dump_ops, &dump_trigger, 0644);
MODULE_PARM_DESC(dump, "write anything to re-decode the CPR fuses");

static int __init r11s_fusecpr_init(void)
{
	pr_info("r11s-fusecpr: loaded (read-only)\n");
	r11s_fuse_dump();
	return 0;
}

static void __exit r11s_fusecpr_exit(void)
{
}

module_init(r11s_fusecpr_init);
module_exit(r11s_fusecpr_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OPPO R11s SDM660 CPR calibration fuse decoder (read-only)");
