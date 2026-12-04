// SPDX-License-Identifier: GPL-2.0-only
/*
 * Read-only probe of the CPU clocks of the SDM630/SDM660 (payton).
 *
 * The msm-4.19 kernel brings up the OSM (Operating State Manager) itself
 * (LUT per speedbin, CPRh, FSMs), the bootloader does not, so until a real
 * CPU frequency driver exists the CPUs run at whatever the boot code left.
 * This tells us what that is, without touching the hardware state:
 *
 *   /sys/kernel/payton_cpufreq/mhz    measured frequency of every CPU (a loop
 *                                     of dependent ALU ops, 1 cycle each,
 *                                     timed against the 19.2 MHz arch timer)
 *   /sys/kernel/payton_cpufreq/regs   PLL/mux/OSM registers of both clusters
 *                                     (only read when this file is read)
 */
#include <linux/init.h>
#include <linux/of.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/smp.h>
#include <linux/cpu.h>
#include <linux/io.h>
#include <linux/delay.h>
#include <linux/sched.h>
#include <linux/preempt.h>
#include <linux/irqflags.h>
#include <asm/arch_timer.h>

#define MEASURE_ITERS	(1UL << 24)	/* 16M iterations, 8 dependent adds each */

struct meas { u64 ticks; };

static void measure_cpu(void *info)
{
	struct meas *m = info;
	unsigned long n = MEASURE_ITERS;
	u64 t0, t1;
	unsigned long x = 1;

	t0 = arch_timer_read_counter();
	while (n--) {
		asm volatile(
			"add %0, %0, #1\n\t"
			"add %0, %0, #1\n\t"
			"add %0, %0, #1\n\t"
			"add %0, %0, #1\n\t"
			"add %0, %0, #1\n\t"
			"add %0, %0, #1\n\t"
			"add %0, %0, #1\n\t"
			"add %0, %0, #1\n\t"
			: "+r" (x));
	}
	t1 = arch_timer_read_counter();
	m->ticks = t1 - t0;
}

static ssize_t mhz_show(struct kobject *kobj, struct kobj_attribute *attr,
			char *buf)
{
	unsigned int cpu;
	int len = 0;

	for_each_online_cpu(cpu) {
		struct meas m = { 0 };
		u64 cycles = (u64)MEASURE_ITERS * 8;
		u64 hz;

		smp_call_function_single(cpu, measure_cpu, &m, 1);
		/* cycles / (ticks / timer_rate) */
		hz = m.ticks ? div64_u64(cycles * arch_timer_get_cntfrq(), m.ticks) : 0;
		len += sysfs_emit_at(buf, len, "cpu%u %llu MHz\n", cpu,
				     div_u64(hz, 1000000));
	}
	return len;
}

static struct { const char *name; phys_addr_t base; size_t size; } regs[] = {
	{ "pwrcl_pll",  0x17916000, 0x40 },	/* MODE L ALPHA USER_CTL CONFIG ... STATUS */
	{ "perfcl_pll", 0x17816000, 0x40 },
	{ "pwrcl_rcg",  0x17911050, 0x8 },	/* CMD_RCGR, CFG_RCGR */
	{ "perfcl_rcg", 0x17811050, 0x8 },
	{ "osm_enable", 0x179c1004, 0x4 },	/* OSM ENABLE_REG */
	{ "osm_perf_pwrcl", 0x179c1f10, 0x4 },	/* DCVS_PERF_STATE_DESIRED */
};

static ssize_t regs_show(struct kobject *kobj, struct kobj_attribute *attr,
			 char *buf)
{
	int len = 0, i;
	u32 off;

	for (i = 0; i < ARRAY_SIZE(regs); i++) {
		void __iomem *p = ioremap(regs[i].base, regs[i].size);

		if (!p) {
			len += sysfs_emit_at(buf, len, "%s: ioremap failed\n",
					     regs[i].name);
			continue;
		}
		for (off = 0; off < regs[i].size; off += 4)
			len += sysfs_emit_at(buf, len, "%s+%02x (%08llx) = %08x\n",
					     regs[i].name, off,
					     (u64)regs[i].base + off,
					     readl_relaxed(p + off));
		iounmap(p);
	}
	return len;
}

static struct kobj_attribute mhz_attr = __ATTR_RO(mhz);
static struct kobj_attribute regs_attr = __ATTR_RO(regs);
static struct attribute *attrs[] = { &mhz_attr.attr, &regs_attr.attr, NULL };
static const struct attribute_group group = { .attrs = attrs };

static int __init payton_osm_probe_init(void)
{
	struct kobject *kobj;

	if (!of_machine_is_compatible("qcom,sdm630-payton") &&
	    !of_machine_is_compatible("motorola,payton"))
		return 0;

	kobj = kobject_create_and_add("payton_cpufreq", kernel_kobj);
	if (!kobj)
		return -ENOMEM;
	return sysfs_create_group(kobj, &group);
}
late_initcall(payton_osm_probe_init);
