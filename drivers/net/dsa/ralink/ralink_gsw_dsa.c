// SPDX-License-Identifier: GPL-2.0
/*
 * DSA integration for the Ralink/MediaTek MT7620 embedded switch fabric.
 */

#include <linux/bitfield.h>
#include <linux/if_bridge.h>
#include <linux/module.h>
#include <net/dsa.h>
#include <net/switchdev.h>

#include "ralink_gsw.h"

static int ralink_gsw_pmcr_speed(int speed)
{
	switch (speed) {
	case SPEED_10:
		return 0;
	case SPEED_100:
		return 1;
	case SPEED_1000:
		return 2;
	default:
		return -EINVAL;
	}
}

static void ralink_gsw_pmcr_write_link(struct ralink_gsw *gsw, int port,
				       bool link, int speed, int duplex,
				       bool tx_pause, bool rx_pause)
{
	u32 val = 0;
	int spd;

	if (port == gsw->cpu_port)
		return;

	if (!link) {
		ralink_gsw_rmw(gsw, MT7620_GSW_PMCR(port),
			       MT7620_PMCR_FORCE | MT7620_PMCR_LINK,
			       MT7620_PMCR_FORCE);
		return;
	}

	val |= MT7620_PMCR_FORCE;
	val |= MT7620_PMCR_MAC_TX_EN;
	val |= MT7620_PMCR_MAC_RX_EN;
	val |= MT7620_PMCR_LINK;

	spd = ralink_gsw_pmcr_speed(speed);
	if (spd < 0) {
		dev_err(gsw->dev, "port %d: unsupported speed %d\n",
			port, speed);
		return;
	}

	val |= MT7620_PMCR_SPEED(spd);

	if (duplex == DUPLEX_FULL)
		val |= MT7620_PMCR_DUPLEX;

	if (tx_pause)
		val |= MT7620_PMCR_TX_FC;

	if (rx_pause)
		val |= MT7620_PMCR_RX_FC;

	ralink_gsw_rmw(gsw, MT7620_GSW_PMCR(port),
		MT7620_PMCR_FORCE |
		MT7620_PMCR_MAC_TX_EN |
		MT7620_PMCR_MAC_RX_EN |
		MT7620_PMCR_SPEED_MASK |
		MT7620_PMCR_DUPLEX |
		MT7620_PMCR_TX_FC |
		MT7620_PMCR_RX_FC |
		MT7620_PMCR_LINK,
		val);
}

static void ralink_gsw_mac_config(struct phylink_config *config,
				  unsigned int mode,
				  const struct phylink_link_state *state)
{
	/* Port mux is configured by the core driver during probe. */
}

static void ralink_gsw_mac_link_down(struct phylink_config *config,
				     unsigned int mode,
				     phy_interface_t interface)
{
	struct dsa_port *dp = dsa_phylink_to_port(config);
	struct ralink_gsw *gsw = dp->ds->priv;

	ralink_gsw_pmcr_write_link(gsw, dp->index, false,
				   SPEED_UNKNOWN, DUPLEX_UNKNOWN,
				   false, false);
}

static void ralink_gsw_mac_link_up(struct phylink_config *config,
				   struct phy_device *phydev,
				   unsigned int mode,
				   phy_interface_t interface,
				   int speed, int duplex,
				   bool tx_pause, bool rx_pause)
{
	struct dsa_port *dp = dsa_phylink_to_port(config);
	struct ralink_gsw *gsw = dp->ds->priv;

	ralink_gsw_pmcr_write_link(gsw, dp->index, true, speed, duplex,
				   tx_pause, rx_pause);
}

static const struct phylink_mac_ops ralink_gsw_phylink_mac_ops = {
	.mac_config	= ralink_gsw_mac_config,
	.mac_link_down	= ralink_gsw_mac_link_down,
	.mac_link_up	= ralink_gsw_mac_link_up,
};

static int ralink_gsw_port_max_mtu(struct dsa_switch *ds, int port)
{
	return RALINK_GSW_MAX_MTU;
}

static void ralink_gsw_phylink_get_caps(struct dsa_switch *ds, int port,
					struct phylink_config *config)
{
	bitmap_zero(config->supported_interfaces, PHY_INTERFACE_MODE_MAX);

	switch (port) {
	case 0 ... 4:
		__set_bit(PHY_INTERFACE_MODE_MII,
			  config->supported_interfaces);

		config->mac_capabilities =
			MAC_10HD | MAC_10FD |
			MAC_100HD | MAC_100FD |
			MAC_SYM_PAUSE | MAC_ASYM_PAUSE;
		break;

	case 6:
		phy_interface_set_rgmii(config->supported_interfaces);

		config->mac_capabilities =
			MAC_10HD | MAC_10FD |
			MAC_100HD | MAC_100FD |
			MAC_1000FD |
			MAC_SYM_PAUSE | MAC_ASYM_PAUSE;
		break;

	default:
		break;
	}
}

static void ralink_gsw_port_set_matrix(struct ralink_gsw *gsw, int port,
				       u8 matrix)
{
	ralink_gsw_rmw(gsw, MT7620_GSW_PCR(port), MT7620_PCR_PORT_MATRIX,
		       FIELD_PREP(MT7620_PCR_PORT_MATRIX, matrix));
}

static void ralink_gsw_update_port_matrices(struct dsa_switch *ds)
{
	struct ralink_gsw *gsw = ds->priv;
	struct dsa_port *dp, *other_dp;
	u8 cpu_matrix = 0;

	dsa_switch_for_each_user_port(dp, ds) {
		u8 matrix = BIT(gsw->cpu_port);

		if (dp->stp_state == BR_STATE_FORWARDING) {
			cpu_matrix |= BIT(dp->index);

			dsa_switch_for_each_user_port(other_dp, ds) {
				if (dp == other_dp)
					continue;

				if (other_dp->stp_state != BR_STATE_FORWARDING)
					continue;

				if (dsa_port_bridge_same(dp, other_dp))
					matrix |= BIT(other_dp->index);
			}
		}

		ralink_gsw_port_set_matrix(gsw, dp->index, matrix);
	}

	ralink_gsw_port_set_matrix(gsw, gsw->cpu_port, cpu_matrix);
}

static int ralink_gsw_port_enable(struct dsa_switch *ds, int port,
				  struct phy_device *phy)
{
	struct ralink_gsw *gsw = ds->priv;

	if (!dsa_is_user_port(ds, port))
		return 0;

	ralink_gsw_rmw(gsw, MT7620_GSW_PMCR(port),
		       MT7620_PMCR_MAC_TX_EN | MT7620_PMCR_MAC_RX_EN,
		       MT7620_PMCR_MAC_TX_EN | MT7620_PMCR_MAC_RX_EN);

	return 0;
}

static void ralink_gsw_port_disable(struct dsa_switch *ds, int port)
{
	struct ralink_gsw *gsw = ds->priv;

	if (!dsa_is_user_port(ds, port))
		return;

	ralink_gsw_rmw(gsw, MT7620_GSW_PMCR(port),
		       MT7620_PMCR_FORCE |
		       MT7620_PMCR_MAC_TX_EN |
		       MT7620_PMCR_MAC_RX_EN |
		       MT7620_PMCR_LINK,
		       MT7620_PMCR_FORCE);
}

static void ralink_gsw_port_stp_state_set(struct dsa_switch *ds, int port,
					  u8 state)
{
	struct ralink_gsw *gsw = ds->priv;
	u8 gsw_state;
	u32 mask = 0;
	u32 val = 0;
	int fid;

	if (!dsa_is_user_port(ds, port))
		return;

	switch (state) {
	case BR_STATE_DISABLED:
		gsw_state = MT7620_GSW_STP_DISABLED;
		break;
	case BR_STATE_BLOCKING:
	case BR_STATE_LISTENING:
		gsw_state = MT7620_GSW_STP_BLOCKING;
		break;
	case BR_STATE_LEARNING:
		gsw_state = MT7620_GSW_STP_LEARNING;
		break;
	case BR_STATE_FORWARDING:
		gsw_state = MT7620_GSW_STP_FORWARDING;
		break;
	default:
		return;
	}

	for (fid = 0; fid < 8; fid++) {
		mask |= GENMASK(1, 0) << (fid * 2);
		val  |= gsw_state << (fid * 2);
	}
	ralink_gsw_rmw(gsw, MT7620_GSW_SSC(port), mask, val);

	ralink_gsw_update_port_matrices(ds);
}

static void ralink_gsw_port_set_learning(struct ralink_gsw *gsw, int port,
					 bool enable)
{
	/*
	 * This must not change the STP state: Linux can request
	 * forwarding-without-learning, so control learning through PSC.SA_DIS.
	 */
	ralink_gsw_rmw(gsw, MT7620_GSW_PSC(port), MT7620_PSC_SA_DIS,
		       enable ? 0 : MT7620_PSC_SA_DIS);
}

static int ralink_gsw_port_pre_bridge_flags(struct dsa_switch *ds, int port,
					    struct switchdev_brport_flags flags,
					    struct netlink_ext_ack *extack)
{
	if (flags.mask & ~BR_LEARNING) {
		NL_SET_ERR_MSG_MOD(extack,
				   "Only BR_LEARNING flag is supported");
		return -EOPNOTSUPP;
	}

	return 0;
}

static int ralink_gsw_port_bridge_flags(struct dsa_switch *ds, int port,
					struct switchdev_brport_flags flags,
					struct netlink_ext_ack *extack)
{
	struct ralink_gsw *gsw = ds->priv;

	if (flags.mask & BR_LEARNING)
		ralink_gsw_port_set_learning(gsw, port,
					     flags.val & BR_LEARNING);

	return 0;
}

static int ralink_gsw_port_bridge_join(struct dsa_switch *ds, int port,
				       struct dsa_bridge bridge,
				       bool *tx_fwd_offload,
				       struct netlink_ext_ack *extack)
{
	*tx_fwd_offload = true;
	ralink_gsw_update_port_matrices(ds);

	return 0;
}

static void ralink_gsw_port_bridge_leave(struct dsa_switch *ds, int port,
					 struct dsa_bridge bridge)
{
	ralink_gsw_update_port_matrices(ds);
}

static int ralink_gsw_setup(struct dsa_switch *ds)
{
	struct ralink_gsw *gsw = ds->priv;
	struct dsa_port *dp;
	int port;

	dsa_switch_for_each_user_port(dp, ds) {
		port = dp->index;
		ralink_gsw_rmw(gsw, MT7620_GSW_PCR(port),
			       MT7620_PCR_PORT_MATRIX |
			       MT7620_PCR_PORT_VLAN,
			       FIELD_PREP(MT7620_PCR_PORT_MATRIX,
					  BIT(gsw->cpu_port)));
	}

	/* CPU port forwards only to DSA user ports. */
	ralink_gsw_rmw(gsw, MT7620_GSW_PCR(gsw->cpu_port),
			MT7620_PCR_PORT_MATRIX |
			MT7620_PCR_PORT_VLAN,
			FIELD_PREP(MT7620_PCR_PORT_MATRIX, gsw->user_port_mask));

	/* Disable CPU special tags; the frame engine carries port metadata. */
	ralink_gsw_rmw(gsw, MT7620_GSW_PVC(gsw->cpu_port),
			MT7620_PVC_EG_TAG | MT7620_PVC_PORT_SPEC_TAG,
			FIELD_PREP(MT7620_PVC_EG_TAG,
				   MT7620_EG_TAG_CONSISTENT));

	return 0;
}

static enum dsa_tag_protocol ralink_gsw_get_tag_protocol(struct dsa_switch *ds,
							 int port,
							 enum dsa_tag_protocol mp)
{
	/*
	 * This is only valid if FE RX can recover source port from the DMA
	 * descriptor and TX can select destination port out-of-band.
	 */
	return DSA_TAG_PROTO_RALINK;
}

static const struct dsa_switch_ops ralink_gsw_ops = {
	.get_tag_protocol	= ralink_gsw_get_tag_protocol,
	.setup			= ralink_gsw_setup,

	.port_enable		= ralink_gsw_port_enable,
	.port_disable		= ralink_gsw_port_disable,
	.port_max_mtu		= ralink_gsw_port_max_mtu,

	.port_bridge_join	= ralink_gsw_port_bridge_join,
	.port_bridge_leave	= ralink_gsw_port_bridge_leave,
	.port_pre_bridge_flags	= ralink_gsw_port_pre_bridge_flags,
	.port_bridge_flags	= ralink_gsw_port_bridge_flags,
	.port_stp_state_set	= ralink_gsw_port_stp_state_set,

	.phylink_get_caps	= ralink_gsw_phylink_get_caps,
};

int ralink_gsw_dsa_register(struct ralink_gsw *gsw)
{
	struct dsa_switch *ds;
	int ret;

	if (!gsw->user_port_mask)
		return 0;

	ds = devm_kzalloc(gsw->dev, sizeof(*ds), GFP_KERNEL);
	if (!ds)
		return -ENOMEM;

	ds->dev = gsw->dev;
	ds->priv = gsw;
	ds->ops = &ralink_gsw_ops;
	ds->phylink_mac_ops = &ralink_gsw_phylink_mac_ops;
	ds->num_ports = RALINK_GSW_NUM_PORTS;
	ds->num_tx_queues = 4;

	gsw->ds = ds;

	ret = dsa_register_switch(ds);
	if (ret) {
		gsw->ds = NULL;
		return dev_err_probe(gsw->dev, ret, "dsa_register_switch\n");
	}

	return 0;
}
EXPORT_SYMBOL_GPL(ralink_gsw_dsa_register);

void ralink_gsw_dsa_unregister(struct ralink_gsw *gsw)
{
	if (!gsw->ds)
		return;

	dsa_unregister_switch(gsw->ds);
	gsw->ds = NULL;
}
EXPORT_SYMBOL_GPL(ralink_gsw_dsa_unregister);
