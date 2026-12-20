/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Minimal vendor adapter and telemetry stubs for MT6768 wmt_drv.ko on
 * Linux 7.4-rc6.
 *
 * Non-essential MediaTek vendor telemetry APIs (AEE/mrdump, clock-buffer
 * debug dump, GPIO register dump, stack trace wrapper) are no-ops here
 * because they do not exist in mainline Linux 7.4.
 *
 * Note: hardware register programming for Connsys/MT6358/BTIF/CONN_MD
 * lives in the real ported source files (mt6768.c, mtk_wcn_consys_hw.c,
 * btif/, conn_md/) and is NOT faked here.
 */

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mm.h>
#include <linux/sched.h>
#include <linux/sched/debug.h>
#include <linux/mmc/card.h>
#include <linux/mmc/sdio_func.h>

#include "connectivity_build_in_adapter.h"
#include "wmt_build_in_adapter.h"

/*
 * SDIO bridge state shared between hif_sdio.c and platform MMC layer.
 * In mainline Linux 7.4, there is no vendor mtk-sd eirq callback hook.
 */
unsigned int wifi_irq;
EXPORT_SYMBOL(wifi_irq);

pm_callback_t mtk_wcn_cmb_sdio_pm_cb;
EXPORT_SYMBOL(mtk_wcn_cmb_sdio_pm_cb);

void *mtk_wcn_cmb_sdio_pm_data;
EXPORT_SYMBOL(mtk_wcn_cmb_sdio_pm_data);

static struct wmt_platform_bridge *g_wmt_bridge;

void wmt_export_platform_bridge_register(struct wmt_platform_bridge *cb)
{
	g_wmt_bridge = cb;
}
EXPORT_SYMBOL(wmt_export_platform_bridge_register);

void wmt_export_platform_bridge_unregister(void)
{
	g_wmt_bridge = NULL;
}
EXPORT_SYMBOL(wmt_export_platform_bridge_unregister);

void mtk_wcn_cmb_sdio_request_eirq_by_wmt(void)
{
}
EXPORT_SYMBOL(mtk_wcn_cmb_sdio_request_eirq_by_wmt);

void wmt_export_mtk_wcn_cmb_sdio_disable_eirq(void)
{
}
EXPORT_SYMBOL(wmt_export_mtk_wcn_cmb_sdio_disable_eirq);

int wmt_export_mtk_wcn_sdio_irq_flag_set(int flag)
{
	return flag;
}
EXPORT_SYMBOL(wmt_export_mtk_wcn_sdio_irq_flag_set);

int connectivity_export_mmc_io_rw_direct(struct mmc_card *card, int write,
					 unsigned int fn, unsigned int addr,
					 u8 in, u8 *out)
{
	(void)card;
	(void)write;
	(void)fn;
	(void)addr;
	(void)in;
	if (out)
		*out = 0;
	return -EOPNOTSUPP;
}
EXPORT_SYMBOL(connectivity_export_mmc_io_rw_direct);

void connectivity_export_show_stack(struct task_struct *tsk, unsigned long *sp)
{
	(void)tsk;
	(void)sp;
	dump_stack();
}
EXPORT_SYMBOL(connectivity_export_show_stack);

void connectivity_export_dump_thread_state(const char *name)
{
	(void)name;
}
EXPORT_SYMBOL(connectivity_export_dump_thread_state);

void connectivity_export_tracing_record_cmdline(struct task_struct *tsk)
{
	(void)tsk;
}
EXPORT_SYMBOL(connectivity_export_tracing_record_cmdline);

void connectivity_export_dump_gpio_info(int start, int end)
{
	(void)start;
	(void)end;
}
EXPORT_SYMBOL(connectivity_export_dump_gpio_info);

int connectivity_export_gpio_get_tristate_input(unsigned int pin)
{
	(void)pin;
	return -EOPNOTSUPP;
}
EXPORT_SYMBOL(connectivity_export_gpio_get_tristate_input);

void connectivity_export_conap_scp_init(unsigned int chip_info,
					phys_addr_t emi_phy_addr)
{
	(void)chip_info;
	(void)emi_phy_addr;
}
EXPORT_SYMBOL(connectivity_export_conap_scp_init);

void connectivity_export_conap_scp_deinit(void)
{
}
EXPORT_SYMBOL(connectivity_export_conap_scp_deinit);

/*
 * Legacy combo-chip (MT6620/6628/6630/6632) debug callbacks omitted from
 * the MT6768 soc1_0 build. MT6768 always dispatches to stp_dbg_soc.c.
 */
int stp_dbg_combo_core_dump(int dump_sink)
{
	(void)dump_sink;
	return -EOPNOTSUPP;
}

unsigned char *stp_dbg_combo_id_to_task(unsigned int id)
{
	(void)id;
	return (unsigned char *)"unknown";
}

int stp_dbg_combo_poll_cpupcr(unsigned int times, unsigned int sleep,
			      unsigned int cmd)
{
	(void)times;
	(void)sleep;
	(void)cmd;
	return -EOPNOTSUPP;
}
