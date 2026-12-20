/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * SM-A225F (MT6768) CCCI UAPI definitions sliced from stock-4.14:
 *   drivers/misc/mediatek/eccci/inc/ccci_core.h
 *
 * Shared between mtk_shim_ccci.ko and userspace smoke tests.
 */

#ifndef CCCI_UAPI_A22_H
#define CCCI_UAPI_A22_H

#ifdef __KERNEL__
#include <linux/ioctl.h>
#include <linux/types.h>
#else
#include <sys/ioctl.h>
#endif

#define CCCI_IOC_MAGIC			'C'

/* Safe offline modem state (stock-4.14 MD_STATE_INVALID) */
#define CCCI_MD_STATE_INVALID		0U

struct ccci_ccb_config {
	unsigned int user_id;
	unsigned char core_id;
	unsigned int dl_page_size;
	unsigned int ul_page_size;
	unsigned int dl_buff_size;
	unsigned int ul_buff_size;
};

struct ccb_ctrl_info {
	unsigned int user_id;
	unsigned int ctrl_offset;
	unsigned int ctrl_addr;
	unsigned int ctrl_length;
};

/* Verified STOCK_EXACT_MATCH ioctls from harness/slices/0x43.md */
#define CCCI_IOC_GET_MD_STATE		_IOR(CCCI_IOC_MAGIC, 1, unsigned int)
#define CCCI_IOC_GET_MD_INFO		_IOR(CCCI_IOC_MAGIC, 8, unsigned int)
#define CCCI_IOC_GET_MD_EX_TYPE		_IOR(CCCI_IOC_MAGIC, 9, unsigned int)
#define CCCI_IOC_GET_SIM_TYPE		_IOR(CCCI_IOC_MAGIC, 26, unsigned int)
#define CCCI_IOC_ENABLE_GET_SIM_TYPE	_IOW(CCCI_IOC_MAGIC, 27, unsigned int)
#define CCCI_IOC_SET_MD_IMG_EXIST	_IOW(CCCI_IOC_MAGIC, 29, unsigned int)
#define CCCI_IOC_GET_MD_IMG_EXIST	_IOR(CCCI_IOC_MAGIC, 30, unsigned int)
#define CCCI_IOC_GET_MD_TYPE		_IOR(CCCI_IOC_MAGIC, 31, unsigned int)
#define CCCI_IOC_GET_MD_TYPE_SAVING	_IOR(CCCI_IOC_MAGIC, 33, unsigned int)
#define CCCI_IOC_GET_EXT_MD_POST_FIX	_IOR(CCCI_IOC_MAGIC, 34, unsigned int)
#define CCCI_IOC_GET_MD_PROTOCOL_TYPE	_IOR(CCCI_IOC_MAGIC, 42, char[16])
#define CCCI_IOC_SIM_LOCK_RANDOM_PATTERN \
	_IOW(CCCI_IOC_MAGIC, 46, unsigned int)
#define CCCI_IOC_SET_BOOT_DATA		_IOW(CCCI_IOC_MAGIC, 47, unsigned int[16])
#define CCCI_IOC_SMEM_BASE		_IOR(CCCI_IOC_MAGIC, 48, unsigned int)
#define CCCI_IOC_SMEM_TX_NOTIFY		_IOW(CCCI_IOC_MAGIC, 50, unsigned int)
#define CCCI_IOC_SMEM_RX_POLL		_IOR(CCCI_IOC_MAGIC, 51, unsigned int)
#define CCCI_IOC_SMEM_GET_STATE		_IOR(CCCI_IOC_MAGIC, 53, unsigned int)
#define CCCI_IOC_SET_MD_BOOT_MODE	_IOW(CCCI_IOC_MAGIC, 58, unsigned int)
#define CCCI_IOC_GET_MD_BOOT_MODE	_IOR(CCCI_IOC_MAGIC, 59, unsigned int)
#define CCCI_IOC_GET_CCB_CONFIG_LENGTH	_IOR(CCCI_IOC_MAGIC, 63, unsigned int)
#define CCCI_IOC_GET_CCB_CONFIG		_IOWR(CCCI_IOC_MAGIC, 64, struct ccci_ccb_config)
#define CCCI_IOC_CCB_CTRL_INFO		_IOWR(CCCI_IOC_MAGIC, 71, struct ccb_ctrl_info)
#define CCCI_IOC_GET_MDINIT_KILLED	_IOR(CCCI_IOC_MAGIC, 72, unsigned int)

#define CCCI_BOOT_DATA_WORDS		16U
#define CCCI_PROTOCOL_TYPE_LEN		16U

#endif /* CCCI_UAPI_A22_H */
