/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _MTK_WCN_CMB_STUB_H_
#define _MTK_WCN_CMB_STUB_H_

#include <linux/pm.h>

#define MTK_WCN_CMB_AUD_IO_NAMING_STYLE_3 1
#define MTK_WCN_CMB_FOR_SDIO_1V_AUTOK 1

enum CMB_STUB_AIF_X {
	CMB_STUB_AIF_0 = 0,
	CMB_STUB_AIF_1 = 1,
	CMB_STUB_AIF_2 = 2,
	CMB_STUB_AIF_3 = 3,
	CMB_STUB_AIF_4 = 4,
	CMB_STUB_AIF_MAX = 5,
};

enum CMB_STUB_AIF_CTRL {
	CMB_STUB_AIF_CTRL_DIS = 0,
	CMB_STUB_AIF_CTRL_EN = 1,
	CMB_STUB_AIF_CTRL_MAX = 2,
};

enum COMBO_FUNC_TYPE {
	COMBO_FUNC_TYPE_BT = 0,
	COMBO_FUNC_TYPE_FM = 1,
	COMBO_FUNC_TYPE_GPS = 2,
	COMBO_FUNC_TYPE_WIFI = 3,
	COMBO_FUNC_TYPE_WMT = 4,
	COMBO_FUNC_TYPE_STP = 5,
	COMBO_FUNC_TYPE_NUM = 6
};

enum COMBO_IF {
	COMBO_IF_UART = 0,
	COMBO_IF_MSDC = 1,
	COMBO_IF_BTIF = 2,
	COMBO_IF_MAX,
};

typedef void (*wmt_bgf_eirq_cb)(void);
typedef int (*wmt_aif_ctrl_cb)(enum CMB_STUB_AIF_X, enum CMB_STUB_AIF_CTRL);
typedef void (*wmt_func_ctrl_cb)(unsigned int, unsigned int);
typedef signed long (*wmt_thermal_query_cb)(void);
typedef int (*wmt_trigger_assert_cb)(void);
typedef int (*wmt_deep_idle_ctrl_cb)(unsigned int);
typedef int (*wmt_func_do_reset)(unsigned int);
typedef unsigned int (*wmt_get_drv_status)(unsigned int);
typedef void (*wmt_clock_fail_dump_cb)(void);

typedef void (*msdc_sdio_irq_handler_t)(void *);
typedef void (*pm_callback_t)(pm_message_t state, void *data);

struct sdio_ops {
	void (*sdio_request_eirq)(msdc_sdio_irq_handler_t irq_handler,
				  void *data);
	void (*sdio_enable_eirq)(void);
	void (*sdio_disable_eirq)(void);
	void (*sdio_register_pm)(pm_callback_t pm_cb, void *data);
};

struct _CMB_STUB_CB_ {
	unsigned int size;
	wmt_aif_ctrl_cb aif_ctrl_cb;
	wmt_func_ctrl_cb func_ctrl_cb;
	wmt_thermal_query_cb thermal_query_cb;
	wmt_trigger_assert_cb trigger_assert_cb;
	wmt_deep_idle_ctrl_cb deep_idle_ctrl_cb;
	wmt_func_do_reset wmt_do_reset_cb;
#if MTK_WCN_CMB_FOR_SDIO_1V_AUTOK
	wmt_get_drv_status get_drv_status_cb;
#endif
	wmt_clock_fail_dump_cb clock_fail_dump_cb;
};

extern struct sdio_ops mt_sdio_ops[4];

int mtk_wcn_cmb_stub_reg(struct _CMB_STUB_CB_ *p_stub_cb);
int mtk_wcn_cmb_stub_unreg(void);
int mtk_wcn_cmb_stub_aif_ctrl(enum CMB_STUB_AIF_X state,
			      enum CMB_STUB_AIF_CTRL ctrl);
static inline int mtk_wcn_cmb_stub_audio_ctrl(enum CMB_STUB_AIF_X state)
{
	(void)state;
	return 0;
}
int mt_combo_plt_enter_deep_idle(enum COMBO_IF src);
int mt_combo_plt_exit_deep_idle(enum COMBO_IF src);
void mtk_wcn_cmb_stub_func_ctrl(unsigned int type, unsigned int on);
int mtk_wcn_cmb_stub_query_ctrl(void);
int mtk_wcn_cmb_stub_trigger_assert(void);
void mtk_wcn_cmb_stub_clock_fail_dump(void);
int mtk_wcn_cmb_stub_do_reset(unsigned int type);

int mtk_wcn_conninfra_reg_readable(void);
int mtk_wcn_conninfra_is_bus_hang(void);
int mtk_wcn_conninfra_conn_bus_dump(void);

int board_sdio_ctrl(unsigned int sdio_port_num, unsigned int on);
int mtk_wcn_sdio_irq_flag_set(int flag);

#if MTK_WCN_CMB_FOR_SDIO_1V_AUTOK
int mtk_wcn_cmb_stub_1vautok_for_dvfs(void);
#endif

int mtk_wcn_wmt_chipid_query(void);
void mtk_wcn_wmt_set_chipid(int chipid);

unsigned int mtk_uart_pdn_enable(char *port, int enable);

#endif
