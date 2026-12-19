> [!IMPORTANT]
> This repository has been superseded by the unified
> [Ralink Ethernet Driver](https://github.com/routerwrt/ralink-eth).
>
> All further development and maintenance take place in the
> unified driver repository.


# Ralink-gsw
net: dsa: ralink: add GSW switch driver

Add a Distributed Switch Architecture (DSA) driver for the
Ralink/MediaTek embedded Ethernet switch (GSW) found in SoCs such as
MT7620

The GSW provides a 5-port Fast Ethernet switch with an internal CPU
port connected to the Frame Engine (FE). This driver integrates the
switch with the Linux DSA framework.

Signed-off-by: Richard van Schagen <richard@routerwrt.org>

