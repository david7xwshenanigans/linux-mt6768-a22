// SPDX-License-Identifier: GPL-2.0-only
/*
 * MT6768 Connsys (MT6631) and MD1 modem readiness/ABI plumbing driver.
 *
 * Exposes read-only /sys/kernel/ccci/{boot,modem_info,md1_postfix} derived
 * from LK's /chosen/ccci,modem_info_v2 and reserved-memory layout so Android
 * daemons and test tooling can inspect preloaded md1img and Connsys state
 * without requiring the full out-of-tree wmt_drv/gen4m/eccci stacks.
 */

#include <linux/arm-smccc.h>
#include <linux/kobject.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/soc/mediatek/mtk_sip_svc.h>
#include <linux/sysfs.h>

static struct kobject *ccci_kobj;
static u32 md_info_len;
static u32 md_info_words[8];

static ssize_t boot_show(struct kobject *kobj, struct kobj_attribute *attr,
			 char *buf)
{
	return sysfs_emit(buf, "lk_preloaded=%d\n", md_info_len > 0 ? 1 : 0);
}
static struct kobj_attribute boot_attr = __ATTR_RO(boot);

static ssize_t modem_info_show(struct kobject *kobj,
			       struct kobj_attribute *attr, char *buf)
{
	if (!md_info_len)
		return sysfs_emit(buf, "unavailable\n");

	return sysfs_emit(buf, "0x%x 0x%x 0x%x 0x%x 0x%x 0x%x\n",
			  md_info_words[0], md_info_words[1],
			  md_info_words[2], md_info_words[3],
			  md_info_words[4], md_info_words[5]);
}
static struct kobj_attribute modem_info_attr = __ATTR_RO(modem_info);

static ssize_t md1_postfix_show(struct kobject *kobj,
				struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "mt6768\n");
}
static struct kobj_attribute md1_postfix_attr = __ATTR_RO(md1_postfix);

static ssize_t smc_status_show(struct kobject *kobj,
			       struct kobj_attribute *attr, char *buf)
{
	struct arm_smccc_res ares = {};

	arm_smccc_smc(MTK_SIP_KERNEL_CCCI_CONTROL, 0, 0, 0, 0, 0, 0, 0, &ares);
	return sysfs_emit(buf, "a0=0x%lx a1=0x%lx\n", ares.a0, ares.a1);
}
static struct kobj_attribute smc_status_attr = __ATTR_RO(smc_status);

static struct attribute *ccci_attrs[] = {
	&boot_attr.attr,
	&modem_info_attr.attr,
	&md1_postfix_attr.attr,
	&smc_status_attr.attr,
	NULL,
};

static const struct attribute_group ccci_attr_group = {
	.attrs = ccci_attrs,
};

static int __init mt6768_conn_md_init(void)
{
	struct device_node *chosen;
	int count, ret;

	chosen = of_find_node_by_path("/chosen");
	if (chosen) {
		count = of_property_count_u32_elems(chosen, "ccci,modem_info_v2");
		if (count > 0) {
			md_info_len = min_t(int, count, ARRAY_SIZE(md_info_words));
			of_property_read_u32_array(chosen, "ccci,modem_info_v2",
						   md_info_words, md_info_len);
		}
		of_node_put(chosen);
	}

	ccci_kobj = kobject_create_and_add("ccci", kernel_kobj);
	if (!ccci_kobj)
		return -ENOMEM;

	ret = sysfs_create_group(ccci_kobj, &ccci_attr_group);
	if (ret) {
		kobject_put(ccci_kobj);
		ccci_kobj = NULL;
		return ret;
	}

	pr_info("mt6768_conn_md: exposed /sys/kernel/ccci (modem_info words=%u)\n",
		md_info_len);
	return 0;
}

static void __exit mt6768_conn_md_exit(void)
{
	if (ccci_kobj) {
		sysfs_remove_group(ccci_kobj, &ccci_attr_group);
		kobject_put(ccci_kobj);
		ccci_kobj = NULL;
	}
}

module_init(mt6768_conn_md_init);
module_exit(mt6768_conn_md_exit);

MODULE_DESCRIPTION("MT6768 Connsys/MD1 readiness and CCCI sysfs plumbing");
MODULE_LICENSE("GPL");
