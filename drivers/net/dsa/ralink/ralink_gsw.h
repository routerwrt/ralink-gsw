/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _RALINK_GSW_H_
#define _RALINK_GSW_H_

#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/if_vlan.h>
#include <linux/io.h>
#include <linux/mutex.h>
#include <linux/phy.h>
#include <linux/regmap.h>
#include <linux/reset.h>
#include <net/dsa.h>

#define RALINK_GSW_NUM_PORTS		8
#define RALINK_GSW_CPU_PORT		6

#define RALINK_GSW_MAX_FRAME_LEN	1522
#define RALINK_GSW_MAX_MTU \
	(RALINK_GSW_MAX_FRAME_LEN - ETH_HLEN - VLAN_HLEN)

/* ARL/global block */
#define MT7620_GSW_PFC			0x0004
#define MT7620_PFC_PPE_PORT		GENMASK(2, 0)
#define MT7620_PFC_PPE_EN		BIT(3)

#define MT7620_GSW_AGC			0x000c
#define MT7620_GSW_MFC			0x0010

#define MT7620_MFC_BC_FFP		GENMASK(31, 24)
#define MT7620_MFC_UNM_FFP		GENMASK(23, 16)
#define MT7620_MFC_UNU_FFP		GENMASK(15, 8)
#define MT7620_MFC_CPU_EN		BIT(7)
#define MT7620_MFC_CPU_PORT		GENMASK(6, 4)

/* Per-port registers */
#define MT7620_GSW_PORT_BASE(p)		(0x2000 + ((p) * 0x100))
#define MT7620_GSW_SSC(p)		(MT7620_GSW_PORT_BASE(p) + 0x0000)
#define MT7620_GSW_PCR(p)		(MT7620_GSW_PORT_BASE(p) + 0x0004)
#define MT7620_GSW_PSC(p)		(MT7620_GSW_PORT_BASE(p) + 0x000c)
#define MT7620_GSW_PVC(p)		(MT7620_GSW_PORT_BASE(p) + 0x0010)

#define MT7620_GSW_TPF(p)		(MT7620_GSW_PORT_BASE(p) + 0x0030)

#define MT7620_GSW_PMCR(p)		(0x3000 + ((p) * 0x100))
#define MT7620_GSW_PMEEECR(p)		(0x3004 + ((p) * 0x100))
#define MT7620_GSW_PMSR(p)		(0x3008 + ((p) * 0x100))

/* TPF: TO_PPE Forwarding Register */
#define MT7620_TPF_IPV4_PPE_UC		BIT(0)
#define MT7620_TPF_IPV4_PPE_MC		BIT(1)
#define MT7620_TPF_IPV4_PPE_IPM		BIT(2)
#define MT7620_TPF_IPV4_PPE_BC		BIT(3)
#define MT7620_TPF_IPV4_PPE_LUC		BIT(4)
#define MT7620_TPF_IPV4_PPE_UN		BIT(5)

#define MT7620_TPF_IPV6_PPE_UC		BIT(8)
#define MT7620_TPF_IPV6_PPE_MC		BIT(9)
#define MT7620_TPF_IPV6_PPE_IPM		BIT(10)
#define MT7620_TPF_IPV6_PPE_BC		BIT(11)
#define MT7620_TPF_IPV6_PPE_LUC		BIT(12)
#define MT7620_TPF_IPV6_PPE_UN		BIT(13)

#define MT7620_TPF_IPV4_PPE_MASK \
	(MT7620_TPF_IPV4_PPE_UC | \
	 MT7620_TPF_IPV4_PPE_MC | \
	 MT7620_TPF_IPV4_PPE_IPM | \
	 MT7620_TPF_IPV4_PPE_LUC | \
	 MT7620_TPF_IPV4_PPE_UN)

#define MT7620_TPF_IPV6_PPE_MASK \
	(MT7620_TPF_IPV6_PPE_UC | \
	 MT7620_TPF_IPV6_PPE_MC | \
	 MT7620_TPF_IPV6_PPE_IPM | \
	 MT7620_TPF_IPV6_PPE_LUC | \
	 MT7620_TPF_IPV6_PPE_UN)

/* SSC: 8 FIDs, 2-bit STP state each */
#define MT7620_GSW_STP_DISABLED		0
#define MT7620_GSW_STP_BLOCKING		1
#define MT7620_GSW_STP_LEARNING		2
#define MT7620_GSW_STP_FORWARDING	3

#define MT7620_PCR_PORT_MATRIX		GENMASK(23, 16)
#define MT7620_PCR_PORT_VLAN		GENMASK(1, 0)
#define MT7620_PVC_EG_TAG		GENMASK(10, 8)
#define MT7620_EG_TAG_CONSISTENT	1
#define MT7620_EG_TAG_UNTAGGED		4
#define MT7620_EG_TAG_TAGGED		6

#define MT7620_PVC_PORT_SPEC_TAG	BIT(5)

#define MT7620_PSC_SA_DIS		BIT(4)

/* PMCR: Port MAC Control Register */
#define MT7620_PMCR_FORCE		BIT(15)
#define MT7620_PMCR_MAC_TX_EN		BIT(14)
#define MT7620_PMCR_MAC_RX_EN		BIT(13)
#define MT7620_PMCR_BACKOFF		BIT(9)
#define MT7620_PMCR_BACKPRES		BIT(8)
#define MT7620_PMCR_RX_FC		BIT(5)
#define MT7620_PMCR_TX_FC		BIT(4)
#define MT7620_PMCR_SPEED_MASK		GENMASK(3, 2)
#define MT7620_PMCR_DUPLEX		BIT(1)
#define MT7620_PMCR_LINK		BIT(0)

#define MT7620_PMCR_SPEED(x)		FIELD_PREP(MT7620_PMCR_SPEED_MASK, (x))

#define MT7620_GSW_PPSC			0x7000
#define MT7620_PPSC_PHY_AP_EN		BIT(31)
#define MT7620_PPSC_PHY_PRE_EN		BIT(30)
#define MT7620_PPSC_PHY_MDC_CFG		GENMASK(29, 24)
#define MT7620_PPSC_EMB_AN_EN		BIT(23)
#define MT7620_PPSC_EEE_AN_EN		GENMASK(21, 16)
#define MT7620_PPSC_PHY_END_ADDR	GENMASK(12, 8)
#define MT7620_PPSC_PHY_ST_ADDR		GENMASK(4, 0)

/* Switch extended/global registers */
#define MT7620_GSW_CKGCR		0x3ff0
#define MT7620_GSW_CPC			0x7010
#define MT7620_GSW_GPC1			0x7014
#define MT7620_GSW_GPC2			0x701c
#define MT7620_GPC1_PHY_DIS		GENMASK(28, 24)
#define MT7620_GPC1_PHY_BASE		GENMASK(20, 16)

/* MDIO PIAC */
#define MT7620_GSW_PIAC			0x7004
#define MT7620_MDIO_TIMEOUT_US		10000

#define MT7620_PIAC_PHY_ACS_ST		BIT(31)
#define MT7620_PIAC_REG_ADDR		GENMASK(29, 25)
#define MT7620_PIAC_PHY_ADDR		GENMASK(24, 20)
#define MT7620_PIAC_CMD			GENMASK(19, 18)
#define MT7620_PIAC_CMD_WRITE		1
#define MT7620_PIAC_CMD_READ		2
#define MT7620_PIAC_ST			GENMASK(17, 16)
#define MT7620_PIAC_ST_START		1
#define MT7620_PIAC_DATA		GENMASK(15, 0)

/* sysctl offsets */
#define MT7620_SYSCFG1			0x14
#define MT7620_GPIOMODE			0x60

#define MT7620_SYSCFG1_PCIE_RC_MODE	BIT(8)
#define MT7620_GE1_MODE			GENMASK(13, 12)
#define MT7620_GE2_MODE			GENMASK(15, 14)

#define MT7620_GE_MODE_RGMII		0
#define MT7620_GE_MODE_MII		1
#define MT7620_GE_MODE_RVMII		2
#define MT7620_GE_MODE_RJ45		3

/*
 * Keep these in the SoC header if they already exist there.
 * They are fallback values for out-of-tree bring-up.
 */
#ifndef MT7620_GPIOMODE_GE1
#define MT7620_GPIOMODE_GE1		BIT(9)
#endif
#ifndef MT7620_GPIOMODE_GE2
#define MT7620_GPIOMODE_GE2		BIT(10)
#endif
#ifndef MT7620_GPIOMODE_MDIO
#define MT7620_GPIOMODE_MDIO		BIT(7)
#endif

enum ralink_gsw_port_role {
	RALINK_GSW_PORT_UNUSED,
	RALINK_GSW_PORT_EPHY,
	RALINK_GSW_PORT_CPU,
	RALINK_GSW_PORT_PPE,
	RALINK_GSW_PORT_EXT_MAC,
	RALINK_GSW_PORT_EXT_PHY,
	RALINK_GSW_PORT_DSA_LINK,
};

struct ralink_gsw_port {
	enum ralink_gsw_port_role	role;
	phy_interface_t			interface;
	u8				fid;
	u16				pvid;
};

struct ralink_gsw_soc_data {
	const char			*name;
};

struct ralink_gsw {
	struct device			*dev;
	void __iomem			*base;
	struct regmap			*sysctl;

	struct clk			*clk;
	struct reset_control		*rst_gsw;
	struct reset_control		*rst_ephy;

	const struct ralink_gsw_soc_data *soc;

	struct mutex			reg_mutex;
	struct mutex			mdio_lock;

	struct dsa_switch		*ds;
	struct ralink_gsw_port		ports[RALINK_GSW_NUM_PORTS];

	u8				user_port_mask;
	u8				ephy_base;
	int				cpu_port;

	bool				ppe_enabled;
};

static inline u32 ralink_gsw_r32(struct ralink_gsw *gsw, u32 reg)
{
	return readl_relaxed(gsw->base + reg);
}

static inline void ralink_gsw_w32(struct ralink_gsw *gsw, u32 reg, u32 val)
{
	writel_relaxed(val, gsw->base + reg);
}

void ralink_gsw_rmw(struct ralink_gsw *gsw, u32 reg, u32 mask, u32 set);

#if IS_ENABLED(CONFIG_NET_DSA)
int ralink_gsw_dsa_register(struct ralink_gsw *gsw);
void ralink_gsw_dsa_unregister(struct ralink_gsw *gsw);
#else
static inline int ralink_gsw_dsa_register(struct ralink_gsw *gsw) { return 0; }
static inline void ralink_gsw_dsa_unregister(struct ralink_gsw *gsw) {}
#endif

#endif /* _RALINK_GSW_H_ */
