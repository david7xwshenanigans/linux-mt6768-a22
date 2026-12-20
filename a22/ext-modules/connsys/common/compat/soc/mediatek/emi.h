/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _COMPAT_SOC_MEDIATEK_EMI_H_
#define _COMPAT_SOC_MEDIATEK_EMI_H_

#define MTK_EMIMPU_NO_PROTECTION	0
#define MTK_EMIMPU_FORBIDDEN		3

struct emimpu_region_t {
	unsigned long long start;
	unsigned long long end;
	unsigned int rg_num;
	unsigned int apc[8];
};

static inline int mtk_emimpu_init_region(struct emimpu_region_t *rg,
					 unsigned int rg_num)
{
	rg->rg_num = rg_num;
	return 0;
}

static inline int mtk_emimpu_set_addr(struct emimpu_region_t *rg,
				      unsigned long long start,
				      unsigned long long end)
{
	rg->start = start;
	rg->end = end;
	return 0;
}

static inline int mtk_emimpu_set_apc(struct emimpu_region_t *rg,
				     unsigned int domain, unsigned int apc)
{
	if (domain < 8)
		rg->apc[domain] = apc;
	return 0;
}

static inline int mtk_emimpu_set_protection(struct emimpu_region_t *rg)
{
	(void)rg;
	return 0;
}

static inline int mtk_emimpu_free_region(struct emimpu_region_t *rg)
{
	(void)rg;
	return 0;
}

#endif
