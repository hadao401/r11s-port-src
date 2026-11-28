// SPDX-License-Identifier: GPL-2.0
/* r11s_osmfsm - dump the live OSM FSM control/timer registers to find out why
 * the sequencer stalls at the safe (GPLL0) source instead of programming the
 * APCS PLL.  Read-only. */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/io.h>
#include <linux/init.h>

#define OSM_BASE	0x179c0000UL

static void __iomem *osm;

static void p(const char *n, unsigned int off)
{
	pr_info("r11s-osmfsm: %-14s [0x%04x] = %08x\n", n, off,
		readl_relaxed(osm + off));
}

static int __init r11s_osmfsm_init(void)
{
	osm = ioremap(OSM_BASE, 0x4000);
	if (!osm)
		return -ENOMEM;

	p("ENABLE", 0x1004);
	p("CYCLE_CNT_CTRL", 0x1F00);
	p("CYCLE_CNT_STS", 0x1F04);
	p("VMIN_REDUC_EN", 0x1034);
	p("VMIN_REDUC_TIMER", 0x1040);
	p("PDN_FSM_CTRL", 0x1070);
	p("CC_BOOST_TMR0", 0x1074);
	p("CC_BOOST_TMR1", 0x1078);
	p("CC_BOOST_TMR2", 0x107C);
	p("DCVS_BOOST_TMR0", 0x1084);
	p("DCVS_BOOST_TMR1", 0x1088);
	p("DCVS_BOOST_TMR2", 0x108C);
	p("PS_BOOST_TMR0", 0x1094);
	p("PS_BOOST_TMR1", 0x1098);
	p("PS_BOOST_TMR2", 0x109C);
	p("BOOST_PROG_SYNC", 0x10A0);
	p("DROOP_CTRL", 0x10A4);
	p("DROOP_RELEASE", 0x10A8);
	p("DCVS_DROOP_TMR", 0x10AC);
	p("PERF_STATE_DESIRED", 0x1F10);
	p("DEV_INTR_STAT", 0x1F14);
	p("DEV_INTR_EN", 0x1F18);
	return 0;
}

static void __exit r11s_osmfsm_exit(void)
{
	if (osm)
		iounmap(osm);
}

module_init(r11s_osmfsm_init);
module_exit(r11s_osmfsm_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OPPO R11s OSM FSM register dump");
