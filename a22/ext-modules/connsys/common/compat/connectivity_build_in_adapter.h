/* SPDX-License-Identifier: GPL-2.0 */
#ifndef CONNECTIVITY_BUILD_IN_ADAPTER_H
#define CONNECTIVITY_BUILD_IN_ADAPTER_H

#include <linux/kernel.h>
#include <linux/sched.h>
#include <linux/mm.h>
#include <linux/dma-mapping.h>
#include <linux/sched/clock.h>
#include <linux/sched/debug.h>
#include <linux/mmc/card.h>

#define KERNEL_CLK_BUF_CHIP_NOT_SUPPORT (-7788)
#define KERNEL_clk_buf_ctrl(id, onoff) do { (void)(id); (void)(onoff); } while (0)
#define KERNEL_clk_buf_show_status_info() do { } while (0)
#define KERNEL_clk_buf_get_xo_en_sta(id) (0)

#define KERNEL_pmic_config_interface(r, v, m, s) \
	do { (void)(r); (void)(v); (void)(m); (void)(s); } while (0)
#define KERNEL_pmic_read_interface(r, v, m, s) \
	do { (void)(r); *(v) = 0; (void)(m); (void)(s); } while (0)
#define KERNEL_pmic_set_register_value(f, v) \
	do { (void)(f); (void)(v); } while (0)
#define KERNEL_pmic_get_register_value(f) ((unsigned short)0)
#define KERNEL_upmu_set_reg_value(r, v) \
	do { (void)(r); (void)(v); } while (0)

#define KERNEL_mmc_io_rw_direct connectivity_export_mmc_io_rw_direct
int connectivity_export_mmc_io_rw_direct(struct mmc_card *card, int write,
					 unsigned int fn, unsigned int addr,
					 u8 in, u8 *out);

#define KERNEL_show_stack connectivity_export_show_stack
#define KERNEL_tracing_record_cmdline connectivity_export_tracing_record_cmdline
#define KERNEL_dump_thread_state connectivity_export_dump_thread_state
#define KERNEL_gpio_dump_regs_range connectivity_export_dump_gpio_info

#define KERNEL_mt_ppm_sysboost_freq
#define KERNEL_mt_ppm_sysboost_core
#define KERNEL_mt_ppm_sysboost_set_core_limit
#define KERNEL_mt_ppm_sysboost_set_freq_limit
#define KERNEL_spm_resource_req

void connectivity_export_show_stack(struct task_struct *tsk, unsigned long *sp);
void connectivity_export_dump_thread_state(const char *name);
void connectivity_export_tracing_record_cmdline(struct task_struct *tsk);
void connectivity_export_dump_gpio_info(int start, int end);
int connectivity_export_gpio_get_tristate_input(unsigned int pin);
void connectivity_export_conap_scp_init(unsigned int chip_info,
					phys_addr_t emi_phy_addr);
void connectivity_export_conap_scp_deinit(void);

#define KERNEL_event_trace_printk(ip, fmt, args...) do { } while (0)

#endif
