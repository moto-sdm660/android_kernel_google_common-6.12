// SPDX-License-Identifier: GPL-2.0
/*
 * Bring-up only: paint a band on the bootloader splash for each boot stage,
 * band n at row n * 100. White = reached, red = panic.
 */
#include <linux/init.h>
#include <linux/mm.h>
#include <linux/payton_dbg.h>
#include <asm/cacheflush.h>
#include <asm/early_ioremap.h>
#include <asm/memory.h>

#define FB_PA	0x9d400000UL
#define STRIDE	(1080 * 4)
#define BAND	(STRIDE * 40)

static bool payton_dbg_lin;

void payton_dbg_linear(void)
{
	payton_dbg_lin = true;
}

void __ref payton_dbg(int stage, u32 color)
{
	phys_addr_t pa = FB_PA + (phys_addr_t)stage * STRIDE * 100;
	u32 *p;
	int i;

	p = payton_dbg_lin ? (u32 *)__va(pa) : early_memremap(pa, BAND);
	if (!p)
		return;
	for (i = 0; i < BAND / 4; i++)
		p[i] = color;
	dcache_clean_inval_poc((unsigned long)p, (unsigned long)p + BAND);
	if (!payton_dbg_lin)
		early_memunmap(p, BAND);
}
