/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * SM-A225F (MT6768) stock-4.14 Camera / ISP / Sensor / AF / EEPROM / FDVT /
 * CCU UAPI definitions for mtk_shim_isp.
 *
 * All struct layouts and ioctl numbers match stock-4.14 LP64 headers:
 *   - drivers/misc/mediatek/cameraisp/src/mt6768/inc/camera_isp.h
 *   - drivers/misc/mediatek/imgsensor/inc/kd_imgsensor.h
 *   - drivers/misc/mediatek/imgsensor/inc/kd_imgsensor_define.h
 *   - drivers/misc/mediatek/cam_cal/inc/cam_cal.h
 *   - drivers/misc/mediatek/cam_cal/inc/cam_cal_define.h
 *   - drivers/misc/mediatek/lens/main/inc/lens_info.h
 *   - drivers/misc/mediatek/cameraisp/fdvt/3.5/inc/camera_fdvt.h
 *   - drivers/misc/mediatek/ccu/src/1.1/ccu_drv.h
 */

#ifndef ISP_UAPI_A22_H
#define ISP_UAPI_A22_H

#ifdef __KERNEL__
#include <linux/ioctl.h>
#include <linux/types.h>
#else
#include <linux/ioctl.h>
#include <linux/types.h>
#endif

/*
 * MT6768 ISP (camera-isp), magic 'k' (0x6b)
 */
#define ISP_MAGIC			'k'
#define ISP_IRQ_TYPE_AMOUNT		10
#define ISP_CAM_DMA_MAX			15

enum isp_irq_type_enum {
	ISP_IRQ_TYPE_INT_CAM_A_ST = 0,
	ISP_IRQ_TYPE_INT_CAM_B_ST,
	ISP_IRQ_TYPE_INT_DIP_A_ST,
	ISP_IRQ_TYPE_INT_CAMSV_0_ST,
	ISP_IRQ_TYPE_INT_CAMSV_1_ST,
	ISP_IRQ_TYPE_INT_CAMSV_2_ST,
	ISP_IRQ_TYPE_INT_CAMSV_3_ST,
	ISP_IRQ_TYPE_INT_CAMSV_4_ST,
	ISP_IRQ_TYPE_INT_CAMSV_5_ST,
	ISP_IRQ_TYPE_INT_UNI_A_ST,
};

struct isp_irq_time_struct {
	__u32 tLastSig_sec;
	__u32 tLastSig_usec;
	__u32 tMark2WaitSig_sec;
	__u32 tMark2WaitSig_usec;
	__u32 tLastSig2GetSig_sec;
	__u32 tLastSig2GetSig_usec;
	__s32 passedbySigcnt;
};

struct isp_wait_irq_st {
	__u32 Clear;
	__u32 St_type;
	__u32 Status;
	__s32 UserKey;
	__u32 Timeout;
	struct isp_irq_time_struct TimeInfo;
};

struct isp_wait_irq_struct {
	__u32 Type;
	__u32 bDumpReg;
	struct isp_wait_irq_st EventInfo;
};

/* Verified stock-4.14 MT6768 ISP commands present in camera_isp.md */
#define ISP_RESET_BY_HWMODULE	_IOW(ISP_MAGIC, 0, unsigned long)
#define ISP_DEBUG_FLAG		_IOW(ISP_MAGIC, 8, unsigned char *)
#define ISP_GET_CUR_SOF		_IOWR(ISP_MAGIC, 15, unsigned char *)
#define ISP_GET_DMA_ERR		_IOWR(ISP_MAGIC, 16, unsigned char *)
#define ISP_GET_INT_ERR		_IOR(ISP_MAGIC, 17, unsigned char *)
#define ISP_GET_DROP_FRAME	_IOWR(ISP_MAGIC, 18, unsigned long)
#define ISP_WAKELOCK_CTRL	_IOWR(ISP_MAGIC, 19, unsigned long)
#define ISP_FLUSH_IRQ_REQUEST	_IOW(ISP_MAGIC, 23, struct isp_wait_irq_struct)
#define ISP_GET_START_TIME	_IOWR(ISP_MAGIC, 24, unsigned char *)
#define ISP_DFS_CTRL		_IOWR(ISP_MAGIC, 25, unsigned int)
#define ISP_VF_LOG		_IOW(ISP_MAGIC, 29, unsigned char *)
#define ISP_GET_VSYNC_CNT	_IOWR(ISP_MAGIC, 30, unsigned int)
#define ISP_RESET_VSYNC_CNT	_IOW(ISP_MAGIC, 31, unsigned int)
#define ISP_SET_PM_QOS		_IOWR(ISP_MAGIC, 40, unsigned int)

/*
 * MT6768 imgsensor (kd_camera_hw) & CAM_CAL/EEPROM, magic 'i' (0x69)
 */
#define IMGSENSORMAGIC		'i'

struct acdk_sensor_mclk_struct {
	__u8 on;
	__u32 freq;
	__u8 tg;
};

#define KDIMGSENSORIOC_X_SET_MCLK_PLL \
	_IOWR(IMGSENSORMAGIC, 60, struct acdk_sensor_mclk_struct)

#define CAM_CALAGIC		'i'

struct stcam_cal_info_struct {
	__u32 u4Offset;
	__u32 u4Length;
	__u32 sensorID;
	__u32 deviceID;
	unsigned char *pu1Params;
	__u32 command;
};

#define CAM_CALIOC_G_READ \
	_IOWR(CAM_CALAGIC, 1, struct stcam_cal_info_struct)

/*
 * MT6768 autofocus lens (MAINAF), magic 'A' (0x41)
 */
#define AF_MAGIC		'A'
#define STRUCT_MOTOR_NAME	32

struct staf_motor_name {
	__u8 uMotorName[STRUCT_MOTOR_NAME];
};

#define AFIOC_T_MOVETO		_IOW(AF_MAGIC, 1, __u32)
#define AFIOC_S_SETDRVNAME	_IOW(AF_MAGIC, 10, struct staf_motor_name)

/*
 * MT6768 face detection (camera-fdvt), magic 'N' (0x4e)
 */
#define FDVT_IOC_MAGIC		'N'

struct fdvt_reg_io {
	__u32 *pAddr;
	__u32 *pData;
	__u32 u4Count;
};

#define FDVT_IOC_G_WAITIRQ \
	_IOR(FDVT_IOC_MAGIC, 2, unsigned int)
#define FDVT_IOC_G_READ_FDREG_CMD \
	_IOWR(FDVT_IOC_MAGIC, 4, struct fdvt_reg_io)

/*
 * MT6768 CCU (ccu), magic 'c' (0x63)
 */
#define CCU_MAGICNO		'c'

#define CCU_IOCTL_DEQUE_COMMAND	_IOWR(CCU_MAGICNO, 2, int)

#endif /* ISP_UAPI_A22_H */
