// SPDX-License-Identifier: GPL-2.0
/*
 * Samsung Galaxy A22 (MT6768) Unstoppable Hard-Reset Hook (VOL_DOWN + POWER)
 *
 * Layered worst-case force-reset architecture:
 *  1. Direct PMIC key callback (from mtk-pmic-keys) + generic input_handler
 *     tracking KEY_POWER and KEY_VOLUMEDOWN simultaneously.
 *  2. Hard-IRQ hrtimer (HRTIMER_MODE_REL_HARD, 5s) that executes even if
 *     userspace, workqueues, scheduler, or locks are completely wedged,
 *     writing directly to MT6768 TOPRGU (0x10007000) WDT_SWRST after flushing
 *     an emergency log message into ramlog.
 *  3. Backed in pure silicon by MT6358 PMIC LP_TWOKEY hardware long-press
 *     reset (PWRKEY + HOMEKEY/VOL_DOWN at 8s via DT mediatek,long-press-mode=<2>),
 *     which resets the SoC even if all 8 ARM CPUs are deadlocked with IRQs off.
 */

#include <linux/atomic.h>
#include <linux/delay.h>
#include <linux/hrtimer.h>
#include <linux/init.h>
#include <linux/input.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/ktime.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/reboot.h>
#include <linux/slab.h>
#include <linux/spinlock.h>

#define MT6768_TOPRGU_PADDR	0x10007000UL
#define MT6768_TOPRGU_SIZE	0x1000UL

/* Samsung S-Boot / MTK non-secure SRAM ram_console (0x0010DC00, 2 KiB) */
#define MT6768_RAM_CONSOLE_PADDR	0x0010DC00UL
#define MT6768_RAM_CONSOLE_SIZE		0x00000800UL
#define RAM_CONSOLE_SIG			0x43474244U /* "DBGC" */
#define RAM_CONSOLE_OFF_LINUX		0x2cU
/* Exact offsets inside struct last_reboot_reason (verified from a22-ksun vmlinux) */
#define RR_OFF_IS_UPLOAD		0x3ecU
#define RR_OFF_UPLOAD_REASON		0x3f0U
#define RR_OFF_IS_POWER_RESET		0x3f4U
#define RR_OFF_POWER_RESET_REASON	0x3f8U

#define SEC_UPLOAD_MAGIC_NORMAL		0x0U
#define SEC_POWER_RESET			0x12345678U
#define SEC_RESET_REASON_RECOVERY	0x12345674U

#define WDT_MODE		0x00
#define WDT_MODE_IRQ_EN		BIT(3)
#define WDT_MODE_KEY		0x22000000U
#define WDT_SWRST		0x14
#define WDT_SWRST_KEY		0x1209U

#define HARD_RESET_HOLD_SEC	5

#define KEY_BIT_POWER		BIT(0)
#define KEY_BIT_VOLDN		BIT(1)
#define KEY_MASK_ALL		(KEY_BIT_POWER | KEY_BIT_VOLDN)

static bool next_boot_recovery = true;
module_param(next_boot_recovery, bool, 0644);
MODULE_PARM_DESC(next_boot_recovery, "Arm Samsung S-Boot SRAM flag to reboot into recovery automatically");

static void __iomem *toprgu_base;
static void __iomem *ram_console_map;
static void __iomem *ram_console_base;
static struct hrtimer hard_reset_timer;
static DEFINE_RAW_SPINLOCK(hard_reset_lock);
static unsigned int held_mask;
static bool timer_armed;

static void a22_arm_recovery_reboot(void)
{
	u32 sig, off_linux;
	void __iomem *rr;

	if (!next_boot_recovery || !ram_console_base)
		return;

	sig = readl(ram_console_base);
	off_linux = readl(ram_console_base + RAM_CONSOLE_OFF_LINUX);
	if (sig != RAM_CONSOLE_SIG || !off_linux ||
	    off_linux + RR_OFF_POWER_RESET_REASON + sizeof(u32) > MT6768_RAM_CONSOLE_SIZE) {
		pr_warn("a22_hard_reset: ram_console SRAM invalid (sig=0x%08x off_linux=0x%x)\n",
			sig, off_linux);
		return;
	}

	rr = ram_console_base + off_linux;
	writel(SEC_UPLOAD_MAGIC_NORMAL, rr + RR_OFF_IS_UPLOAD);
	writel(0, rr + RR_OFF_UPLOAD_REASON);
	writel(SEC_POWER_RESET, rr + RR_OFF_IS_POWER_RESET);
	writel(SEC_RESET_REASON_RECOVERY, rr + RR_OFF_POWER_RESET_REASON);
	wmb();
}

static void a22_force_hw_reset_now(void)
{
	a22_arm_recovery_reboot();
	pr_emerg("a22_hard_reset: VOL_DOWN + POWER held for %ds — forcing immediate TOPRGU hardware reset (recovery armed)!\n",
		 HARD_RESET_HOLD_SEC);

	/* Ensure console/ramlog writes reach DRAM before resetting SoC */
	wmb();
	mdelay(10);

	if (toprgu_base) {
		u32 reg;

		reg = readl(toprgu_base + WDT_MODE);
		reg &= ~WDT_MODE_IRQ_EN;
		writel(reg | WDT_MODE_KEY, toprgu_base + WDT_MODE);
		wmb();

		while (1) {
			writel(WDT_SWRST_KEY, toprgu_base + WDT_SWRST);
			wmb();
			mdelay(5);
		}
	}

	emergency_restart();
}

static enum hrtimer_restart a22_hard_reset_timer_cb(struct hrtimer *timer)
{
	unsigned long flags;
	bool still_held;

	raw_spin_lock_irqsave(&hard_reset_lock, flags);
	still_held = (held_mask == KEY_MASK_ALL);
	timer_armed = false;
	raw_spin_unlock_irqrestore(&hard_reset_lock, flags);

	if (still_held)
		a22_force_hw_reset_now();

	return HRTIMER_NORESTART;
}

void a22_hard_reset_report_key(unsigned int code, bool pressed);

void a22_hard_reset_report_key(unsigned int code, bool pressed)
{
	unsigned long flags;
	unsigned int bit;

	if (code == KEY_POWER)
		bit = KEY_BIT_POWER;
	else if (code == KEY_VOLUMEDOWN)
		bit = KEY_BIT_VOLDN;
	else
		return;

	raw_spin_lock_irqsave(&hard_reset_lock, flags);
	if (pressed)
		held_mask |= bit;
	else
		held_mask &= ~bit;

	if (held_mask == KEY_MASK_ALL) {
		if (!timer_armed) {
			timer_armed = true;
			hrtimer_start(&hard_reset_timer,
				      ktime_set(HARD_RESET_HOLD_SEC, 0),
				      HRTIMER_MODE_REL_HARD);
			pr_warn("a22_hard_reset: VOL_DOWN + POWER pressed, reset in %ds\n",
				HARD_RESET_HOLD_SEC);
		}
	} else if (timer_armed) {
		timer_armed = false;
		hrtimer_try_to_cancel(&hard_reset_timer);
	}
	raw_spin_unlock_irqrestore(&hard_reset_lock, flags);
}
EXPORT_SYMBOL_GPL(a22_hard_reset_report_key);

static void a22_hard_reset_event(struct input_handle *handle,
				 unsigned int type, unsigned int code,
				 int value)
{
	if (type == EV_KEY && (code == KEY_POWER || code == KEY_VOLUMEDOWN))
		a22_hard_reset_report_key(code, value != 0);
}

static int a22_hard_reset_connect(struct input_handler *handler,
				  struct input_dev *dev,
				  const struct input_device_id *id)
{
	struct input_handle *handle;
	int err;

	handle = kzalloc(sizeof(*handle), GFP_KERNEL);
	if (!handle)
		return -ENOMEM;

	handle->dev = dev;
	handle->handler = handler;
	handle->name = "a22_hard_reset";

	err = input_register_handle(handle);
	if (err)
		goto err_free;

	err = input_open_device(handle);
	if (err)
		goto err_unreg;

	return 0;

err_unreg:
	input_unregister_handle(handle);
err_free:
	kfree(handle);
	return err;
}

static void a22_hard_reset_disconnect(struct input_handle *handle)
{
	input_close_device(handle);
	input_unregister_handle(handle);
	kfree(handle);
}

static const struct input_device_id a22_hard_reset_ids[] = {
	{
		.flags = INPUT_DEVICE_ID_MATCH_EVBIT | INPUT_DEVICE_ID_MATCH_KEYBIT,
		.evbit = { BIT_MASK(EV_KEY) },
		.keybit = { [BIT_WORD(KEY_POWER)] = BIT_MASK(KEY_POWER) },
	},
	{
		.flags = INPUT_DEVICE_ID_MATCH_EVBIT | INPUT_DEVICE_ID_MATCH_KEYBIT,
		.evbit = { BIT_MASK(EV_KEY) },
		.keybit = { [BIT_WORD(KEY_VOLUMEDOWN)] = BIT_MASK(KEY_VOLUMEDOWN) },
	},
	{ },
};

static struct input_handler a22_hard_reset_handler = {
	.event		= a22_hard_reset_event,
	.connect	= a22_hard_reset_connect,
	.disconnect	= a22_hard_reset_disconnect,
	.name		= "a22_hard_reset",
	.id_table	= a22_hard_reset_ids,
};

static int __init a22_hard_reset_early_init(void)
{
	phys_addr_t page_base = MT6768_RAM_CONSOLE_PADDR & PAGE_MASK;
	size_t page_off = MT6768_RAM_CONSOLE_PADDR - page_base;

	hrtimer_setup(&hard_reset_timer, a22_hard_reset_timer_cb,
		      CLOCK_MONOTONIC, HRTIMER_MODE_REL_HARD);

	toprgu_base = ioremap(MT6768_TOPRGU_PADDR, MT6768_TOPRGU_SIZE);
	if (!toprgu_base)
		pr_warn("a22_hard_reset: failed to map TOPRGU at 0x%lx, will fallback to emergency_restart\n",
			MT6768_TOPRGU_PADDR);

	ram_console_map = ioremap_wc(page_base,
				     PAGE_ALIGN(page_off + MT6768_RAM_CONSOLE_SIZE));
	if (ram_console_map) {
		ram_console_base = ram_console_map + page_off;
		a22_arm_recovery_reboot();
		pr_info("a22_hard_reset: next reboot armed for RECOVERY via SRAM 0x%lx (off_linux=0x%x)\n",
			MT6768_RAM_CONSOLE_PADDR,
			readl(ram_console_base + RAM_CONSOLE_OFF_LINUX));
	} else {
		pr_warn("a22_hard_reset: failed to map ram_console SRAM at 0x%lx\n",
			MT6768_RAM_CONSOLE_PADDR);
	}

	return 0;
}
arch_initcall(a22_hard_reset_early_init);

static int __init a22_hard_reset_input_init(void)
{
	int err;

	err = input_register_handler(&a22_hard_reset_handler);
	if (err)
		pr_err("a22_hard_reset: failed to register input handler (%d)\n", err);
	else
		pr_info("a22_hard_reset: VOL_DOWN + POWER hard-reset hook active (5s TOPRGU + 8s PMIC silicon)\n");

	return err;
}
late_initcall(a22_hard_reset_input_init);

MODULE_AUTHOR("Zears14");
MODULE_DESCRIPTION("Samsung Galaxy A22 VOL_DOWN+POWER Hard-Reset Hook");
MODULE_LICENSE("GPL v2");
