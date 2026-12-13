// SPDX-License-Identifier: GPL-2.0-only
/*
 * archflip bring-up helper for Samsung Galaxy Z Flip 3 (samsung-b2q / SM8350):
 *  - Disables Qualcomm Gunyah/Haven hypervisor watchdog (~10s hard reset)
 *  - Enables DSI0 INTF (0x0ae36000, verified from live.dtb) command-mode
 *    autorefresh so simple-framebuffer console updates live on screen.
 */
#include <linux/arm-smccc.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/printk.h>

#define B2Q_DSI0_INTF_BASE		0x0ae36000
#define INTF_TEAR_TEAR_CHECK_EN		0x284
#define INTF_TEAR_AUTOREFRESH_CONFIG	0x2b4

static int __init archflip_bringup_init(void)
{
	struct arm_smccc_res res;
	void __iomem *intf;
	u32 te, ar;

	if (!of_machine_is_compatible("samsung,b2q"))
		return 0;

	/* Disable Gunyah/Haven watchdog (same SMCCC call as gunyah_wdt.c) */
	arm_smccc_1_1_smc(ARM_SMCCC_CALL_VAL(ARM_SMCCC_FAST_CALL, ARM_SMCCC_SMC_32,
					     ARM_SMCCC_OWNER_VENDOR_HYP, 0x0005),
			  BIT(1), 0, &res);
	pr_info("archflip: gunyah wdt disable -> %ld\n", (long)res.a0);

	/* Only touch DSI0 INTF autorefresh when using simple-framebuffer (not real MDSS) */
	if (of_find_compatible_node(NULL, NULL, "simple-framebuffer")) {
		intf = ioremap(B2Q_DSI0_INTF_BASE, 0x300);
		if (intf) {
			te = readl_relaxed(intf + INTF_TEAR_TEAR_CHECK_EN);
			ar = readl_relaxed(intf + INTF_TEAR_AUTOREFRESH_CONFIG);
			if (te & BIT(0)) {
				writel(BIT(31) | 1, intf + INTF_TEAR_AUTOREFRESH_CONFIG);
				pr_info("archflip: dsi0 autorefresh enabled (te=%#x prev_ar=%#x)\n", te, ar);
			}
			iounmap(intf);
		}
	}

	return 0;
}
arch_initcall(archflip_bringup_init);
