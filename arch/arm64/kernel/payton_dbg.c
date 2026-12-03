// SPDX-License-Identifier: GPL-2.0
/*
 * Bring-up only: paint a band on the bootloader splash for each boot stage,
 * band n at row n * 100. White = reached, red = panic.
 */
#include <linux/init.h>
#include <linux/io.h>
#include <linux/mm.h>
#include <linux/payton_dbg.h>
#include <asm/cacheflush.h>
#include <asm/early_ioremap.h>
#include <asm/memory.h>

#define FB_PA	0x9d400000UL
#define STRIDE	(1080 * 4)
#define BAND	(STRIDE * 40)

static u32 *payton_fb;	/* ioremap_wc of the whole splash, once vmalloc works */
static bool payton_dbg_lin;

void payton_dbg_linear(void)
{
	payton_fb = ioremap_wc(FB_PA, 1080 * 1920 * 4);
	payton_dbg_lin = payton_fb != NULL;
}

static bool payton_booted;

void __ref payton_dbg(int stage, u32 color)
{
	if (stage >= 7)
		payton_booted = true;

	size_t off = (size_t)stage * STRIDE * 100;
	u32 *p;
	int i;

	p = payton_dbg_lin ? (u32 *)((u8 *)payton_fb + off) :
			     early_memremap(FB_PA + off, BAND);
	if (!p)
		return;
	for (i = 0; i < BAND / 4; i++)
		p[i] = color;
	if (!payton_dbg_lin) {
		dcache_clean_inval_poc((unsigned long)p, (unsigned long)p + BAND);
		early_memunmap(p, BAND);
	}
}

/* On panic: the tail of the kernel log, drawn in 16x32 text over the splash */
#include <linux/font.h>
#include <linux/kmsg_dump.h>
#include <linux/string.h>

#define SCALE	2
#define COLS	(1080 / (8 * SCALE))
#define ROWS	(1920 / (16 * SCALE))

static char pd_rows[ROWS][COLS + 1];
static int pd_head, pd_count;
static char pd_line[1024];

static void pd_push(const char *s, int n)
{
	char *r = pd_rows[pd_head];

	if (n > COLS)
		n = COLS;
	memcpy(r, s, n);
	r[n] = 0;
	pd_head = (pd_head + 1) % ROWS;
	if (pd_count < ROWS)
		pd_count++;
}

static void pd_glyph(u32 *fb, int col, int row, unsigned char c, u32 fg)
{
	const unsigned char *g = (const unsigned char *)font_vga_8x16.data + c * 16;
	int x, y, sx, sy;

	for (y = 0; y < 16; y++)
		for (x = 0; x < 8; x++) {
			u32 v = (g[y] & (0x80 >> x)) ? fg : 0xff000000;

			for (sy = 0; sy < SCALE; sy++)
				for (sx = 0; sx < SCALE; sx++)
					fb[(row * 16 * SCALE + y * SCALE + sy) * 1080 +
					   col * 8 * SCALE + x * SCALE + sx] = v;
		}
}

/*
 * A printk console that draws straight on the bootloader's framebuffer: no
 * fbcon, no DRM, nothing that can take the screen over. Each new line goes
 * to the next text row, wrapping at the bottom; ">" marks the next row, so
 * the newest line is the one right above it.
 */
#include <linux/console.h>

static bool payton_con_off;
static int pc_row, pc_col;
static char pc_cur[COLS + 1];

static void pc_clear_row(int row)
{
	u32 *p = payton_fb + (size_t)row * 16 * SCALE * 1080;
	int i;

	for (i = 0; i < 16 * SCALE * 1080; i++)
		p[i] = 0xff000000;
}

static void pc_flush_line(void)
{
	u32 fg = 0xffffffff;
	int c;

	pc_cur[pc_col] = 0;
	if (strstr(pc_cur, "BRING-UP") || strstr(pc_cur, "panic") ||
	    strstr(pc_cur, "Unable") || strstr(pc_cur, "Internal error") ||
	    strstr(pc_cur, "BUG"))
		fg = 0xffff4040;
	else if (strstr(pc_cur, "failed") || strstr(pc_cur, "error"))
		fg = 0xffffd000;

	pc_clear_row(pc_row);
	for (c = 0; c < pc_col; c++)
		pd_glyph(payton_fb, c, pc_row, pc_cur[c], fg);
	pc_row = (pc_row + 1) % ROWS;
	pc_clear_row(pc_row);
	pd_glyph(payton_fb, 0, pc_row, '>', 0xff00c000);
	pc_col = 0;
}

static void payton_con_write(struct console *con, const char *s, unsigned int n)
{
	if (!payton_dbg_lin || payton_con_off)
		return;
	while (n--) {
		unsigned char ch = *s++;

		if (ch == '\n') {
			pc_flush_line();
			continue;
		}
		if (ch == '\t')
			ch = ' ';
		if (ch < 32 || ch > 126)
			continue;
		pc_cur[pc_col++] = ch;
		if (pc_col >= COLS)
			pc_flush_line();
	}
}

static struct console payton_con = {
	.name	= "paytonfb",
	.write	= payton_con_write,
	.flags	= CON_PRINTBUFFER | CON_ENABLED,
	.index	= -1,
};

/* Blank the console and restart at the top row (so the next lines stay readable) */
void payton_con_clear(void)
{
	int r;

	if (!payton_dbg_lin)
		return;
	for (r = 0; r < ROWS; r++)
		pc_clear_row(r);
	pc_row = 0;
	pc_col = 0;
}

static int __init payton_con_init(void)
{
	if (!payton_dbg_lin)
		return 0;
	pc_clear_row(0);
	register_console(&payton_con);
	return 0;
}
early_initcall(payton_con_init);

void payton_dbg_panic_log(void)
{
	struct kmsg_dump_iter iter;
	u32 *fb = payton_fb;
	size_t len;
	int i, r, c;

	if (!payton_dbg_lin)
		return;
	payton_con_off = true;	/* the panic screen is drawn once, whole */
	kmsg_dump_rewind(&iter);
	while (kmsg_dump_get_line(&iter, false, pd_line, sizeof(pd_line) - 1, &len)) {
		char *s = pd_line, *e;

		pd_line[len] = 0;
		/* drop the "[    1.234567] " timestamp */
		if (s[0] == '[' && (e = strstr(s, "] ")))
			s = e + 2;
		len = strcspn(s, "\n");
		do {
			pd_push(s, min_t(int, len, COLS));
			s += min_t(int, len, COLS);
			len -= min_t(int, len, COLS);
		} while (len > 0);
	}
	for (i = 0; i < 1080 * 1920; i++)
		fb[i] = 0xff000000;
	for (r = 0; r < pd_count; r++) {
		const char *t = pd_rows[(pd_head - pd_count + r + ROWS) % ROWS];

		for (c = 0; t[c] && c < COLS; c++)
			pd_glyph(fb, c, r, t[c],
				 strstr(t, "panic") || strstr(t, "Unable") ||
				 strstr(t, "Internal error") ? 0xffff4040 : 0xffffffff);
	}
}

/*
 * payton_reboot_after=N: warm reboot to the bootloader N seconds after boot,
 * so that pstore keeps the log of a userspace that never gets to adb (the
 * power + volume down reset is a PMIC reset and loses the RAM).
 */
#include <linux/moduleparam.h>
#include <linux/reboot.h>
#include <linux/workqueue.h>

static int payton_reboot_after;
core_param(payton_reboot_after, payton_reboot_after, int, 0644);

#include <linux/fs.h>
#include <linux/fs_struct.h>
#include <linux/sched/task.h>
#include <linux/vmalloc.h>

#define PAYTON_RAMOOPS_PA	0xaf000000UL
#define PAYTON_RAMOOPS_SIZE	0xc0000

static int payton_dump_file(const char *path, const void *buf, size_t len)
{
	struct file *f;
	loff_t pos = 0;
	ssize_t n;

	struct task_struct *init;
	struct path root;

	/* kernel threads still sit in the initramfs: use init's root instead */
	init = find_get_task_by_vpid(1);
	if (!init)
		return -ESRCH;
	task_lock(init);
	get_fs_root(init->fs, &root);
	task_unlock(init);
	put_task_struct(init);
	f = file_open_root(&root, path + 1, O_WRONLY | O_CREAT | O_TRUNC | O_LARGEFILE, 0644);
	path_put(&root);
	if (IS_ERR(f))
		return PTR_ERR(f);
	n = kernel_write(f, buf, len, &pos);
	vfs_fsync(f, 0);
	filp_close(f, NULL);
	return n < 0 ? n : 0;
}

static void payton_save_logs(void);

/* Save this boot's logs where the recovery can read them, then reboot. */
static void payton_reboot_fn(struct work_struct *w)
{
	pr_emerg("payton: payton_reboot_after=%d expired, saving logs\n",
		 payton_reboot_after);
	payton_save_logs();
	kernel_restart("bootloader");
}

/*
 * payton_dump_period=N: also save the logs every N seconds without
 * rebooting, so whatever happens there's a recent copy to read back.
 */
static int payton_dump_period;
core_param(payton_dump_period, payton_dump_period, int, 0644);

static void payton_dump_fn(struct work_struct *w);
static DECLARE_DELAYED_WORK(payton_dump_work, payton_dump_fn);

#include <linux/thermal.h>

static void payton_log_temps(void)
{
	static const char * const zones[] = {
		"cpu0-thermal", "cpu1-thermal", "cpu2-thermal", "cpu3-thermal",
		"cpuss0-thermal", "cpuss1-thermal", "pwr-cluster-thermal",
		"gpu-thermal", "aoss-thermal",
	};
	char line[256];
	int i, n = 0, t;

	for (i = 0; i < ARRAY_SIZE(zones); i++) {
		struct thermal_zone_device *tz = thermal_zone_get_zone_by_name(zones[i]);

		if (IS_ERR(tz) || thermal_zone_get_temp(tz, &t))
			continue;
		n += scnprintf(line + n, sizeof(line) - n, " %.*s=%d", 6, zones[i], t / 1000);
	}
	pr_info("payton: temps C:%s\n", n ? line : " (none)");
}

#define PAYTON_ST_MAX	12
static u32 payton_st[PAYTON_ST_MAX];

static void payton_status_paint(void)
{
	int i, x, y;

	if (!payton_dbg_lin)
		return;
	for (i = 0; i < PAYTON_ST_MAX; i++) {
		int x0 = 1080 - 90 * (i + 1);

		if (!payton_st[i])
			continue;
		for (y = 10; y < 80; y++)
			for (x = x0; x < x0 + 70; x++)
				payton_fb[y * 1080 + x] = payton_st[i];
	}
}

void payton_status(int idx, u32 color)
{
	if (idx < 0 || idx >= PAYTON_ST_MAX)
		return;
	payton_st[idx] = color;
	pr_info("payton: status %d = %06x\n", idx, color & 0xffffff);
	payton_status_paint();
}
EXPORT_SYMBOL_GPL(payton_status);

static void payton_dump_fn(struct work_struct *w)
{
	payton_status_paint();
	payton_log_temps();
	payton_save_logs();
	if (payton_dump_period > 0)
		schedule_delayed_work(&payton_dump_work, payton_dump_period * HZ);
}

static void payton_save_logs(void)
{
	/* not /metadata: it is small and aconfigd needs the room early */
	static const char * const dirs[] = { "/data" };
	struct kmsg_dump_iter iter;
	size_t sz = 4 << 20, len = 0;
	char path[64];
	char *buf;
	int i, ret = -ENOMEM;

	buf = vmalloc(sz);
	if (buf) {
		kmsg_dump_rewind(&iter);
		kmsg_dump_get_buffer(&iter, false, buf, sz, &len);
	}
	for (i = 0; buf && i < ARRAY_SIZE(dirs); i++) {
		snprintf(path, sizeof(path), "%s/payton-kmsg.txt", dirs[i]);
		ret = payton_dump_file(path, buf, len);
		pr_emerg("payton: %s: %d (%zu bytes)\n", path, ret, len);
		if (ret)
			continue;
		snprintf(path, sizeof(path), "%s/payton-ramoops.bin", dirs[i]);
		ret = payton_dump_file(path, __va(PAYTON_RAMOOPS_PA), PAYTON_RAMOOPS_SIZE);
		pr_emerg("payton: %s: %d\n", path, ret);
		break;
	}
	vfree(buf);
}
static DECLARE_DELAYED_WORK(payton_reboot_work, payton_reboot_fn);

/*
 * payton_dump_bdev=/dev/block/by-name/X: on every reboot, write the logs raw
 * to that partition (by then Android has unmounted /data):
 *   "PAYTONLOG" magic, u32 kmsg length, u32 ramoops length, kmsg, ramoops
 * Read back with: dd if=/dev/block/by-name/X of=log.bin bs=1M count=6
 */
static char *payton_dump_bdev;
core_param(payton_dump_bdev, payton_dump_bdev, charp, 0644);

static int payton_raw_dump(struct notifier_block *nb, unsigned long action, void *data)
{
	struct kmsg_dump_iter iter;
	size_t sz = 4 << 20, len = 0;
	char *buf;
	u32 *hdr;
	int ret;

	if (!payton_dump_bdev || !payton_dump_bdev[0])
		return NOTIFY_DONE;
	buf = vmalloc(sz + PAYTON_RAMOOPS_SIZE + 64);
	if (!buf)
		return NOTIFY_DONE;
	pr_emerg("payton: reboot (%lu, %s), saving logs to %s\n", action,
		 data ? (char *)data : "-", payton_dump_bdev);
	memset(buf, 0, 64);
	memcpy(buf, "PAYTONLOG", 9);
	kmsg_dump_rewind(&iter);
	kmsg_dump_get_buffer(&iter, false, buf + 64, sz, &len);
	memcpy(buf + 64 + len, __va(PAYTON_RAMOOPS_PA), PAYTON_RAMOOPS_SIZE);
	hdr = (u32 *)(buf + 12);
	hdr[0] = len;
	hdr[1] = PAYTON_RAMOOPS_SIZE;
	ret = payton_dump_file(payton_dump_bdev, buf, 64 + len + PAYTON_RAMOOPS_SIZE);
	pr_emerg("payton: raw dump: %d\n", ret);
	vfree(buf);
	return NOTIFY_DONE;
}

static struct notifier_block payton_raw_nb = {
	.notifier_call = payton_raw_dump,
	.priority = INT_MAX,
};

static int __init payton_reboot_init(void)
{
	register_reboot_notifier(&payton_raw_nb);
	if (payton_reboot_after > 0)
		schedule_delayed_work(&payton_reboot_work, payton_reboot_after * HZ);
	if (payton_dump_period > 0)
		schedule_delayed_work(&payton_dump_work, payton_dump_period * HZ);
	return 0;
}
late_initcall(payton_reboot_init);

/*
 * payton_reset_to_bootloader=1: make any reset (panic, watchdog...) land in
 * the bootloader, as downstream's "reboot bootloader" does: the Motorola
 * bootloader reads the IMEM restart reason. From there, Recovery Mode boots
 * the stock kernel, which can read this kernel's pstore console.
 */
#define PAYTON_IMEM_RESTART_REASON	0x146bf65c
#define PAYTON_RESTART_BOOTLOADER	0x77665500

static bool payton_reset_to_bootloader;

/*
 * Written as soon as the command line is parsed (setup_arch), not from an
 * initcall: a hang or reset before the initcalls must land in the bootloader
 * too, with the RAM (and the pstore console in it) intact.
 */
static int __init payton_reset_to_bootloader_early(char *arg)
{
	void __iomem *imem;

	payton_reset_to_bootloader = true;
	imem = early_memremap(PAYTON_IMEM_RESTART_REASON, 4);
	if (imem) {
		writel(PAYTON_RESTART_BOOTLOADER, imem);
		dcache_clean_inval_poc((unsigned long)imem,
				       (unsigned long)imem + 4);
		early_memunmap(imem, 4);
	}
	return 0;
}
early_param("payton_reset_to_bootloader", payton_reset_to_bootloader_early);

/*
 * payton_panic_on_reboot=1: every restart request (adb reboot, init, sysrq,
 * orderly reboot after a thermal event...) panics first, so that it goes
 * through the same path as a crash: kmsg and console to pstore, warm reset,
 * bootloader. Used by machine_restart().
 */
bool payton_panic_on_reboot;
core_param(payton_panic_on_reboot, payton_panic_on_reboot, bool, 0644);

/*
 * Last line of defence: whoever resets the machine through the restart
 * handler chain without going through machine_restart() panics here first.
 */
#include <linux/reboot.h>
#include <linux/panic.h>

static int payton_restart_trap(struct notifier_block *nb, unsigned long mode,
			       void *cmd)
{
	if (payton_panic_on_reboot && atomic_read(&panic_cpu) == -1)
		panic("payton: restart handler called (cmd=%s)",
		      cmd ? (char *)cmd : "none");
	return NOTIFY_DONE;
}

static struct notifier_block payton_restart_nb = {
	.notifier_call = payton_restart_trap,
	.priority = 255,
};

static int __init payton_restart_trap_init(void)
{
	return register_restart_handler(&payton_restart_nb);
}
early_initcall(payton_restart_trap_init);

static int __init payton_restart_reason_init(void)
{
	void __iomem *imem;

	if (!payton_reset_to_bootloader)
		return 0;
	imem = ioremap(PAYTON_IMEM_RESTART_REASON, 4);
	if (!imem)
		return 0;
	writel(PAYTON_RESTART_BOOTLOADER, imem);
	iounmap(imem);
	pr_info("payton: any reset now goes to the bootloader\n");
	return 0;
}
arch_initcall(payton_restart_reason_init);

/*
 * Hang watchdog: a bus hang usually stalls only the CPU that made the access.
 * If the kernel hasn't finished its initcalls 20 s after boot, keep drawing
 * the tail of the log on the screen from another CPU.
 */
#include <linux/delay.h>
#include <linux/kthread.h>

static int payton_hang_wd(void *unused)
{
	msleep(20000);
	while (!payton_booted && !kthread_should_stop()) {
		pr_emerg("payton: still in initcalls, drawing the log\n");
		payton_dbg_panic_log();
		msleep(5000);
		/* give up after ~45 s: panic, so the log reaches pstore */
		if (ktime_get_boottime_seconds() > 45)
			panic("payton: hung in initcalls");
	}
	return 0;
}

static int __init payton_hang_wd_init(void)
{
	kthread_run(payton_hang_wd, NULL, "payton_wd");
	return 0;
}
early_initcall(payton_hang_wd_init);

/* DEBUG payton: log a step and write the logs to /data right now (the phone may die in the next one) */
void payton_dbg_sync(const char *what)
{
	pr_emerg("payton: STEP %s\n", what);
	payton_save_logs();
}
