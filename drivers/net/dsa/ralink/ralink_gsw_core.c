// SPDX-License-Identifier: GPL-2.0
/*
 * Core support for the Ralink/MediaTek MT7620 embedded switch fabric.
 *
 * This file owns the switch MMIO block, syscon muxing, MDIO controller,
 * resets and static port topology. DSA policy lives in ralink_gsw_dsa.c.
 */

#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/ethtool.h>
#include <linux/iopoll.h>
#include <linux/mfd/syscon.h>
#include <linux/mii.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_mdio.h>
#include <linux/of_net.h>
#include <linux/of_platform.h>
#include <linux/phy.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/reset.h>

#include "ralink_gsw.h"

void ralink_gsw_rmw(struct ralink_gsw *gsw, u32 reg, u32 mask, u32 set)
{
	u32 val;

	mutex_lock(&gsw->reg_mutex);

	val = ralink_gsw_r32(gsw, reg);
	val &= ~mask;
	val |= set & mask;
	ralink_gsw_w32(gsw, reg, val);

	mutex_unlock(&gsw->reg_mutex);
}
EXPORT_SYMBOL_GPL(ralink_gsw_rmw);

static int ralink_gsw_mdio_wait(struct ralink_gsw *gsw)
{
	u32 val;

	return readl_poll_timeout(gsw->base + MT7620_GSW_PIAC, val,
				  !(val & MT7620_PIAC_PHY_ACS_ST),
				  1, MT7620_MDIO_TIMEOUT_US);
}

static int ralink_gsw_phy_read(struct ralink_gsw *gsw, int phy, int reg,
			       u16 *val)
{
	u32 cmd;
	int ret;

	mutex_lock(&gsw->mdio_lock);

	ret = ralink_gsw_mdio_wait(gsw);
	if (ret)
		goto out;

	cmd = MT7620_PIAC_PHY_ACS_ST |
	      FIELD_PREP(MT7620_PIAC_REG_ADDR, reg) |
	      FIELD_PREP(MT7620_PIAC_PHY_ADDR, phy) |
	      FIELD_PREP(MT7620_PIAC_CMD, MT7620_PIAC_CMD_READ) |
	      FIELD_PREP(MT7620_PIAC_ST, MT7620_PIAC_ST_START);

	ralink_gsw_w32(gsw, MT7620_GSW_PIAC, cmd);

	ret = ralink_gsw_mdio_wait(gsw);
	if (ret) {
		dev_err(gsw->dev, "MDIO read timeout: phy=%d reg=%d\n",
			phy, reg);
		goto out;
	}

	*val = FIELD_GET(MT7620_PIAC_DATA,
			 ralink_gsw_r32(gsw, MT7620_GSW_PIAC));

out:
	mutex_unlock(&gsw->mdio_lock);

	return ret;
}

static int ralink_gsw_phy_write(struct ralink_gsw *gsw, int phy, int reg,
				u16 val)
{
	u32 cmd;
	int ret;

	mutex_lock(&gsw->mdio_lock);

	ret = ralink_gsw_mdio_wait(gsw);
	if (ret)
		goto out;

	cmd = MT7620_PIAC_PHY_ACS_ST |
	      FIELD_PREP(MT7620_PIAC_REG_ADDR, reg) |
	      FIELD_PREP(MT7620_PIAC_PHY_ADDR, phy) |
	      FIELD_PREP(MT7620_PIAC_CMD, MT7620_PIAC_CMD_WRITE) |
	      FIELD_PREP(MT7620_PIAC_ST, MT7620_PIAC_ST_START) |
	      FIELD_PREP(MT7620_PIAC_DATA, val);

	ralink_gsw_w32(gsw, MT7620_GSW_PIAC, cmd);

	ret = ralink_gsw_mdio_wait(gsw);
	if (ret)
		dev_err(gsw->dev, "MDIO write timeout: phy=%d reg=%d\n",
			phy, reg);

out:
	mutex_unlock(&gsw->mdio_lock);

	return ret;
}

static int ralink_gsw_mdio_bus_read(struct mii_bus *bus, int addr, int regnum)
{
	struct ralink_gsw *gsw = bus->priv;
	u16 val;
	int ret;

	ret = ralink_gsw_phy_read(gsw, addr, regnum, &val);
	if (ret)
		return ret;

	return val;
}

static int ralink_gsw_mdio_bus_write(struct mii_bus *bus, int addr, int regnum,
				     u16 val)
{
	struct ralink_gsw *gsw = bus->priv;

	return ralink_gsw_phy_write(gsw, addr, regnum, val);
}

static int ralink_gsw_mdio_register(struct ralink_gsw *gsw)
{
	struct device_node *mdio_np;
	struct mii_bus *bus;
	int ret;

	mdio_np = of_get_child_by_name(gsw->dev->of_node, "mdio");
	if (!mdio_np)
		return 0;

	bus = devm_mdiobus_alloc(gsw->dev);
	if (!bus) {
		of_node_put(mdio_np);
		return -ENOMEM;
	}

	bus->name = "ralink-gsw-mdio";
	bus->read = ralink_gsw_mdio_bus_read;
	bus->write = ralink_gsw_mdio_bus_write;
	bus->parent = gsw->dev;
	bus->priv = gsw;
	strscpy(bus->id, dev_name(gsw->dev), MII_BUS_ID_SIZE);

	ret = devm_of_mdiobus_register(gsw->dev, bus, mdio_np);
	of_node_put(mdio_np);
	if (ret)
		return dev_err_probe(gsw->dev, ret,
				"failed to register MDIO bus\n");

	return 0;
}

static int mt7620_gsw_set_ge_mode(struct ralink_gsw *gsw, int ge, int mode,
				  bool need_mdio)
{
	u32 mode_mask, mode_val;
	u32 gpio_mask = 0;
	u32 gpio_set = 0;
	int ret;

	switch (ge) {
	case 1:
		mode_mask = MT7620_GE1_MODE;
		mode_val = FIELD_PREP(MT7620_GE1_MODE, mode);
		gpio_mask |= MT7620_GPIOMODE_GE1;
		break;
	case 2:
		mode_mask = MT7620_GE2_MODE;
		mode_val = FIELD_PREP(MT7620_GE2_MODE, mode);
		gpio_mask |= MT7620_GPIOMODE_GE2;

		if (mode == MT7620_GE_MODE_RJ45)
			gpio_set |= MT7620_GPIOMODE_GE2;
		break;
	default:
		return -EINVAL;
	}

	ret = regmap_update_bits(gsw->sysctl, MT7620_SYSCFG1, mode_mask,
				 mode_val);
	if (ret)
		return ret;

	if (need_mdio)
		gpio_mask |= MT7620_GPIOMODE_MDIO;

	/* For normal GE/MDIO operation the corresponding GPIO mode bits are 0. */
	return regmap_update_bits(gsw->sysctl, MT7620_GPIOMODE, gpio_mask,
				  gpio_set);
}

static int mt7620_gsw_setup_p5_mux(struct ralink_gsw *gsw)
{
	if (gsw->ports[5].role == RALINK_GSW_PORT_UNUSED)
		return 0;

	switch (gsw->ports[5].interface) {
	case PHY_INTERFACE_MODE_NA:
	case PHY_INTERFACE_MODE_RGMII:
	case PHY_INTERFACE_MODE_RGMII_ID:
	case PHY_INTERFACE_MODE_RGMII_RXID:
	case PHY_INTERFACE_MODE_RGMII_TXID:
		return mt7620_gsw_set_ge_mode(gsw, 1, MT7620_GE_MODE_RGMII,
					      true);
	case PHY_INTERFACE_MODE_MII:
		return mt7620_gsw_set_ge_mode(gsw, 1, MT7620_GE_MODE_MII,
					      true);
	case PHY_INTERFACE_MODE_RMII:
		return mt7620_gsw_set_ge_mode(gsw, 1, MT7620_GE_MODE_RVMII,
					      true);
	default:
		return dev_err_probe(gsw->dev, -EINVAL,
				     "unsupported p5 interface %d\n",
				     gsw->ports[5].interface);
	}
}

static int mt7620_gsw_setup_p4_mux(struct ralink_gsw *gsw)
{
	if (gsw->ports[4].role == RALINK_GSW_PORT_UNUSED)
		return 0;

	if (gsw->ports[4].role == RALINK_GSW_PORT_EPHY)
		return mt7620_gsw_set_ge_mode(gsw, 2, MT7620_GE_MODE_RJ45,
					      false);

	switch (gsw->ports[4].interface) {
	case PHY_INTERFACE_MODE_NA:
	case PHY_INTERFACE_MODE_RGMII:
	case PHY_INTERFACE_MODE_RGMII_ID:
	case PHY_INTERFACE_MODE_RGMII_RXID:
	case PHY_INTERFACE_MODE_RGMII_TXID:
		return mt7620_gsw_set_ge_mode(gsw, 2, MT7620_GE_MODE_RGMII,
					      true);
	case PHY_INTERFACE_MODE_MII:
		return mt7620_gsw_set_ge_mode(gsw, 2, MT7620_GE_MODE_MII,
					      true);
	case PHY_INTERFACE_MODE_RMII:
		return mt7620_gsw_set_ge_mode(gsw, 2, MT7620_GE_MODE_RVMII,
					      true);
	default:
		return dev_err_probe(gsw->dev, -EINVAL,
				     "unsupported p4 interface %d\n",
				     gsw->ports[4].interface);
	}
}

static void mt7620_gsw_setup_ephy_visibility(struct ralink_gsw *gsw)
{
	u32 phy_dis = 0;
	u32 val = 0;
	u16 adv, bmcr;
	bool embedded = false;
	int p, phy, start, end;

	for (p = 0; p <= 4; p++) {
		if (gsw->ports[p].role == RALINK_GSW_PORT_EPHY)
			embedded = true;
		else
			phy_dis |= BIT(p);
	}

	ralink_gsw_rmw(gsw, MT7620_GSW_GPC1,
		       MT7620_GPC1_PHY_DIS | MT7620_GPC1_PHY_BASE,
		       FIELD_PREP(MT7620_GPC1_PHY_DIS, phy_dis) |
		       FIELD_PREP(MT7620_GPC1_PHY_BASE, gsw->ephy_base));

	if (embedded && gsw->rst_ephy) {
		reset_control_assert(gsw->rst_ephy);
		usleep_range(10, 20);
		reset_control_deassert(gsw->rst_ephy);
		usleep_range(10, 20);
	}

	adv = ADVERTISE_CSMA |
		ADVERTISE_10HALF |
		ADVERTISE_10FULL |
		ADVERTISE_100HALF |
		ADVERTISE_100FULL |
		ADVERTISE_PAUSE_CAP;

	val |= MT7620_PPSC_PHY_AP_EN;
	val |= MT7620_PPSC_PHY_PRE_EN;
	val |= FIELD_PREP(MT7620_PPSC_PHY_MDC_CFG, 5);

	if (embedded)
		val |= MT7620_PPSC_EMB_AN_EN;

	start = gsw->ephy_base;
	end = gsw->ephy_base + 4;

	val |= FIELD_PREP(MT7620_PPSC_PHY_ST_ADDR, start);
	val |= FIELD_PREP(MT7620_PPSC_PHY_END_ADDR, end);
	ralink_gsw_w32(gsw, MT7620_GSW_PPSC, val);

	for (p = 0; p <= 4; p++) {
		if (gsw->ports[p].role != RALINK_GSW_PORT_EPHY)
			continue;

		phy = gsw->ephy_base + p;

		ralink_gsw_phy_write(gsw, phy, MII_ADVERTISE, adv);
		if (!ralink_gsw_phy_read(gsw, phy, MII_BMCR, &bmcr)) {
			bmcr |= BMCR_ANRESTART | BMCR_ANENABLE;
			ralink_gsw_phy_write(gsw, phy, MII_BMCR, bmcr);
		}

		/* Disable EEE on the embedded PHY page used by the SDK. */
		ralink_gsw_phy_write(gsw, phy, 31, 0xb000);
		ralink_gsw_phy_write(gsw, phy, 17, 0x0000);
	}
}

static void mt7620_gsw_ppe_redirect_port(struct ralink_gsw *gsw, int port,
					 bool enable)
{
	u32 val = 0;

	if (enable)
		val = MT7620_TPF_IPV4_PPE_MASK;

	ralink_gsw_w32(gsw, MT7620_GSW_TPF(port), val);
}

static void mt7620_gsw_ppe_redirect(struct ralink_gsw *gsw, bool enable)
{
	int port;

	for (port = 0; port <= 5; port++) {
		if (!enable ||
		    gsw->ports[port].role != RALINK_GSW_PORT_UNUSED)
			mt7620_gsw_ppe_redirect_port(gsw, port, enable);
	}
}

static void mt7620_gsw_port_force_link(struct ralink_gsw *gsw, int port,
				       int speed)
{
	u32 val;

	/*
	 * Keep the known-good SDK values for now. Once PMCR bit definitions are
	 * fully verified, this can be replaced by a field-prep helper.
	 */
	switch (speed) {
	case SPEED_100:
		val = 0x0005e337;
		break;
	case SPEED_1000:
	default:
		val = 0x0005e33b;
		break;
	}

	ralink_gsw_w32(gsw, MT7620_GSW_PMCR(port), val);
}

static int mt7620_gsw_hw_init(struct ralink_gsw *gsw)
{
	u32 flood_ports;
	int ret;

	ret = regmap_update_bits(gsw->sysctl, MT7620_SYSCFG1,
				 MT7620_SYSCFG1_PCIE_RC_MODE,
				 MT7620_SYSCFG1_PCIE_RC_MODE);
	if (ret)
		return ret;

	/* Keep RX/TX switch clocks running; SDK avoids clock gating here. */
	ralink_gsw_rmw(gsw, MT7620_GSW_CKGCR, GENMASK(5, 4), 0);

	ret = mt7620_gsw_setup_p5_mux(gsw);
	if (ret)
		return ret;

	ret = mt7620_gsw_setup_p4_mux(gsw);
	if (ret)
		return ret;

	mt7620_gsw_setup_ephy_visibility(gsw);

	/* CPU port is connected to the frame engine. */
	mt7620_gsw_port_force_link(gsw, gsw->cpu_port, SPEED_1000);

	/* Preserve the known-good flood domain: ports 0-6, excluding PPE p7. */
	flood_ports = GENMASK(RALINK_GSW_CPU_PORT, 0);
	ralink_gsw_w32(gsw, MT7620_GSW_MFC,
		       FIELD_PREP(MT7620_MFC_BC_FFP, flood_ports) |
		       FIELD_PREP(MT7620_MFC_UNM_FFP, flood_ports) |
		       FIELD_PREP(MT7620_MFC_UNU_FFP, flood_ports) |
		       MT7620_MFC_CPU_EN |
		       FIELD_PREP(MT7620_MFC_CPU_PORT, gsw->cpu_port));

	/* Enable the switch-side PPE port path; policy stays in the FE/PPE. */
	ralink_gsw_w32(gsw, MT7620_GSW_PFC,
		       MT7620_PFC_PPE_EN |
		       FIELD_PREP(MT7620_PFC_PPE_PORT, 7));

	return 0;
}

static void mt7620_gsw_parse_ports(struct ralink_gsw *gsw)
{
	struct device_node *ports, *port_np;
	struct device_node *np = gsw->dev->of_node;

	gsw->cpu_port = RALINK_GSW_CPU_PORT;

	ports = of_get_child_by_name(np, "ports");
	if (!ports)
		return;

	for_each_available_child_of_node(ports, port_np) {
		struct ralink_gsw_port *p;
		struct device_node *phy_np;
		u32 reg;

		if (of_property_read_u32(port_np, "reg", &reg))
			continue;

		if (reg >= RALINK_GSW_NUM_PORTS)
			continue;

		p = &gsw->ports[reg];
		p->role = RALINK_GSW_PORT_UNUSED;
		p->interface = PHY_INTERFACE_MODE_NA;

		of_get_phy_mode(port_np, &p->interface);

		if (of_property_present(port_np, "ethernet")) {
			p->role = RALINK_GSW_PORT_CPU;
			gsw->cpu_port = reg;
		} else if (of_property_present(port_np, "link")) {
			p->role = RALINK_GSW_PORT_DSA_LINK;
		} else if (of_property_present(port_np, "fixed-link")) {
			p->role = RALINK_GSW_PORT_EXT_MAC;
		} else {
			phy_np = of_parse_phandle(port_np, "phy-handle", 0);
			if (phy_np) {
				p->role = reg <= 4 ?
					  RALINK_GSW_PORT_EPHY :
					  RALINK_GSW_PORT_EXT_PHY;
				if (p->role == RALINK_GSW_PORT_EPHY)
					gsw->user_port_mask |= BIT(reg);
				of_node_put(phy_np);
			}
		}
	}

	of_node_put(ports);
}

static int mt7620_gsw_ppe_get(struct ralink_gsw *gsw)
{
	struct device_node *ppe_np, *fe_np;
	struct platform_device *fe_pdev;

	ppe_np = of_parse_phandle(gsw->dev->of_node, "ralink,ppe", 0);
	if (!ppe_np)
		return 0;

	fe_np = of_get_parent(ppe_np);
	of_node_put(ppe_np);
	if (!fe_np)
		return -EINVAL;

	fe_pdev = of_find_device_by_node(fe_np);
	of_node_put(fe_np);

	if (!fe_pdev)
		return -EPROBE_DEFER;

	if (!device_is_bound(&fe_pdev->dev)) {
		put_device(&fe_pdev->dev);
		return -EPROBE_DEFER;
	}

	put_device(&fe_pdev->dev);

	gsw->ppe_enabled = true;

	return 0;
}

static int ralink_gsw_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	const struct ralink_gsw_soc_data *soc;
	struct ralink_gsw *gsw;
	int ret;

	soc = of_device_get_match_data(dev);
	if (!soc)
		return dev_err_probe(dev, -EINVAL, "missing match data\n");

	gsw = devm_kzalloc(dev, sizeof(*gsw), GFP_KERNEL);
	if (!gsw)
		return -ENOMEM;

	gsw->dev = dev;
	gsw->soc = soc;
	platform_set_drvdata(pdev, gsw);

	mutex_init(&gsw->reg_mutex);
	mutex_init(&gsw->mdio_lock);

	gsw->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(gsw->base))
		return dev_err_probe(dev, PTR_ERR(gsw->base),
				     "failed to map registers\n");

	gsw->sysctl = syscon_regmap_lookup_by_phandle(dev->of_node,
						       "ralink,sysctl");
	if (IS_ERR(gsw->sysctl))
		return dev_err_probe(dev, PTR_ERR(gsw->sysctl),
				     "failed to get sysctl regmap\n");

	gsw->clk = devm_clk_get_optional_enabled(dev, "ephy");
	if (IS_ERR(gsw->clk))
		return dev_err_probe(dev, PTR_ERR(gsw->clk),
				     "failed to enable EPHY clock\n");

	gsw->rst_gsw = devm_reset_control_get_optional_exclusive(dev, "gsw");
	if (IS_ERR(gsw->rst_gsw))
		return dev_err_probe(dev, PTR_ERR(gsw->rst_gsw),
				     "failed to get GSW reset\n");

	gsw->rst_ephy = devm_reset_control_get_optional_exclusive(dev, "ephy");
	if (IS_ERR(gsw->rst_ephy))
		return dev_err_probe(dev, PTR_ERR(gsw->rst_ephy),
				     "failed to get EPHY reset\n");

	if (gsw->rst_gsw) {
		ret = reset_control_deassert(gsw->rst_gsw);
		if (ret)
			return dev_err_probe(dev, ret,
					     "failed to deassert GSW reset\n");
	}

	if (gsw->rst_ephy) {
		ret = reset_control_deassert(gsw->rst_ephy);
		if (ret)
			return dev_err_probe(dev, ret,
					     "failed to deassert EPHY reset\n");
	}

	gsw->ephy_base = 0;

	mt7620_gsw_parse_ports(gsw);

	ret = mt7620_gsw_ppe_get(gsw);
	if (ret)
		return dev_err_probe(dev, ret, "PPE not ready\n");

	ret = mt7620_gsw_hw_init(gsw);
	if (ret)
		return dev_err_probe(dev, ret, "hw init\n");

	ret = ralink_gsw_mdio_register(gsw);
	if (ret)
		return dev_err_probe(dev, ret, "mdio register\n");

	ret = ralink_gsw_dsa_register(gsw);
	if (ret)
		return dev_err_probe(dev, ret, "dsa register\n");

	if (gsw->ppe_enabled)
		mt7620_gsw_ppe_redirect(gsw, true);

	dev_info(dev, "Ralink GSW initialized\n");

	return ret;
}

static void ralink_gsw_remove(struct platform_device *pdev)
{
	struct ralink_gsw *gsw = platform_get_drvdata(pdev);

	if (gsw->ppe_enabled)
		mt7620_gsw_ppe_redirect(gsw, false);

	ralink_gsw_dsa_unregister(gsw);
}

static const struct ralink_gsw_soc_data mt7620_data = {
	.name = "mt7620",
};

static const struct of_device_id ralink_gsw_of_match[] = {
	{ .compatible = "mediatek,mt7620-gsw", .data = &mt7620_data },
	{ .compatible = "ralink,mt7620-gsw-core", .data = &mt7620_data },
	{ }
};
MODULE_DEVICE_TABLE(of, ralink_gsw_of_match);

static struct platform_driver ralink_gsw_driver = {
	.probe	= ralink_gsw_probe,
	.remove	= ralink_gsw_remove,
	.driver	= {
		.name = "ralink-gsw",
		.of_match_table = ralink_gsw_of_match,
	},
};
module_platform_driver(ralink_gsw_driver);

MODULE_AUTHOR("Richard van Schagen <richard@routerwrt.org>");
MODULE_DESCRIPTION("Core driver for Ralink/MediaTek MT7620 GSW");
MODULE_LICENSE("GPL");
