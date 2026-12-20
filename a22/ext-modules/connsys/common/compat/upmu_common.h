/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _COMPAT_UPMU_COMMON_H_
#define _COMPAT_UPMU_COMMON_H_

enum {
	PMIC_RG_LDO_VCN28_HW0_OP_EN = 0,
	PMIC_RG_LDO_VCN28_HW0_OP_CFG,
	PMIC_RG_LDO_VCN33_HW0_OP_EN,
	PMIC_RG_LDO_VCN33_HW0_OP_CFG,
};

#define MT6358_LDO_VCN18_OP_EN		0x1c5a
#define MT6358_LDO_VCN33_OP_EN		0x1d1e

static inline void pmic_set_register_value(int flagname, unsigned int val)
{
	(void)flagname;
	(void)val;
}

#endif
