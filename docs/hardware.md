# Hardware

The SGIN T10S is a 10.1 inch Android tablet. These notes are from one unit.

## Identification

| Property | Value |
| --- | --- |
| Brand / model (build.prop) | SGIN / T10S |
| Board name (build.prop) | a523_y83_arm64 ("A523 Y83") |
| Android | 14 |
| Kernel name of the SoC | sun55iw3p1 |
| `ro.surface_flinger.primary_display_orientation` | ORIENTATION_90 (the panel is mounted sideways) |

## Main parts

| Part | Chip | Bus | Linux |
| --- | --- | --- | --- |
| SoC | Allwinner A523, 8x Cortex-A55 | | mainline (sun55i) |
| RAM | 3 GiB (`ro.boot.dramsize=3072`) | | |
| Storage | eMMC, about 116 GiB | mmc2 | mainline sunxi-mmc (not used by this project) |
| microSD | | mmc0 | mainline sunxi-mmc |
| Display | 800x1280 MIPI DSI panel "JT101" with a Chipone ICNL9951R TDDI, 4 lanes, video mode | DSI1 (0x5508000), TCON-LCD1 (0x5502000), DE33 | sun4i-drm with kernel/patches 0001-0005, panel driver in kernel/drivers |
| Touch | the same ICNL9951R (TDDI) | I2C | kernel/drivers/chipone-tcs |
| Wi-Fi / Bluetooth | AICSemi AIC8800D80 | Wi-Fi on SDIO (mmc1, 0x4021000), Bluetooth on UART1 | Wi-Fi: AICSemi's driver as packaged by radxa-pkg/aic8800. Bluetooth: hci_uart (btattach, H4) at 115200 bit/s |
| PMIC | X-Powers AXP717 (called AXP2202 by the vendor) and AXP313A | I2C | mainline axp20x (battery, USB power, power key, regulators) |
| GPU | Mali-G57 (id 0x9091, 1 core) | 0x1800000, power domain GPU of the PCK-600 | mainline panfrost; Mesa 25.0 (bookworm-backports) |
| Backlight | PWM0 channel 0 on PD23, 50 kHz | PWM0 (0x2000c00) | kernel/drivers/pwm-sun55i + pwm-backlight |
| Volume keys | two buttons on a resistor ladder | LRADC (0x2009800) | mainline sun4i-lradc-keys with kernel/patches 0008 (see below) |
| LCD bias supply | probably an Awinic AW3750x or a TI TPS65132 compatible, at 0x3e; enables on PL12 and PL13 | I2C1 (0x2502400) | not described; left as the boot loader set it (see below) |
| Accelerometer | Silan SC7A20 (WHO_AM_I 0x11) at 0x19, interrupt PH11 | I2C1 (0x2502400, PH2/PH3) | mainline st_accel; mount matrix in the device tree and in /etc/udev/hwdb.d (see below) |
| USB-C | USB device (gadget) | | USB serial gadget (ttyGS0) |

## Display details

- The panel is portrait, 800x1280. In the tablet it is mounted so that the panel's right side is up, so the
  screen is used as 1280x800 landscape. The device tree gives the panel `rotation = <90>` ("Right Side Up").
- Timing (from the stock U-Boot): 800x1280, hsync 840-844, htotal 884, vsync 1430-1434, vtotal 1454,
  pixel clock 77 MHz (59.9 Hz). The DSI link runs at 462 Mbit/s per lane.
- The panel only accepts its init commands while the DSI clock lane is in HS mode.
- The A523 differs from older Allwinner SoCs in the display path in these ways (all handled by the patches):
  - The DE output is routed to a TCON by a mux register in the DE top block (offset 0x010).
  - With DSI, the TCON dclk divider is 1, the CPU trigger start delay is about 2 lines, and the DSI video
    start delay is 1.
  - The DSI controller must be reset before it is enabled, because the boot loader leaves it running.
  - The D-PHY PLL is set as 24 MHz * N / (M1 + 1).
- The touch controller reports 1280x800 landscape coordinates, which match the rotated screen.

## LCD bias supply

- Something at I2C1 address 0x3e answers with registers 0x00-0x04 = 14 14 00 33 0d, 0xff = 0x80, and 0xff
  everywhere else that was read. This is the register map of the LCD bias supplies at that address (positive
  output at 0x00, negative at 0x01, discharge settings at 0x03, control at 0x04 on the Awinic AW37503): 0x14
  means +6.0 V and -6.0 V, and 0x33 has active discharge on for both outputs. The exact part is not known.
- The vendor device tree does not list it. The stock U-Boot's panel code ("LCD_panel_init") does its own I2C
  access ("lcd i2c ret=%d value=%d").
- PL12 and PL13 (lcd_gpio_3 and lcd_gpio_4 in the vendor device tree) are outputs, high. Pulling either one low
  blanks the screen until the panel is reset and initialised again, so they are taken to be the enables of
  the two outputs.
- Linux leaves all of this as the boot loader set it. That is enough while the panel stays on. Switching the
  panel's power off and on (for suspend, say) would need the supply described, for example with the mainline
  awinic,aw37503 driver once the part is confirmed.

## Wi-Fi details

- The SDIO bus only works above 25 MHz with the sample phase at 180 degrees (kernel/patches 0006).
- The chip comes up with a random MAC address on every boot. The root file system tells NetworkManager to use a
  stable address made from the machine-id (/etc/NetworkManager/conf.d/t10s-wifi-mac.conf).

## Boot chain

See [boot.md](boot.md).

## Power domains (PCK-600)

The A523 PCK-600 at 0x7060000 has eight domains: 0 VE, 1 GPU, 2 VI, 3 VO0, 4 VO1, 5 DE, 6 NAND, 7 PCIE
(the same numbers as the vendor device tree). The mainline driver switches off every domain that no device
claims once its consumers have probed; `pd_ignore_unused` does not stop this. The display is on VO0 (TCON-LCD1,
DSI, D-PHY) and DE (mixer, DE33 clocks), so those nodes must name their domains. Without that, the running
display loses power about ten seconds after boot, the next register access hangs the bus, and the watchdog
resets the tablet.

## Accelerometer details

- Held upright in landscape (as the screen is used), the chip reads +1 g on X; lying screen up, -1 g on Z;
  standing on its right edge, -1 g on Y.
- As systemd's 60-sensor.hwdb asks for rotated panels, the mount matrix gives the axes of the panel (portrait,
  right side up), not of the casing: `-1, 0, 0; 0, 1, 0; 0, 0, 1`. iio-sensor-proxy then reports "right-up"
  for the usual landscape position, which matches the panel orientation the display driver reports, and
  "normal", "left-up" and "bottom-up" as the tablet is turned clockwise.
- systemd's 60-sensor.hwdb has a PineTab2 entry that matches every SC7A20 in a device tree, and
  iio-sensor-proxy takes that matrix over the device tree's. The root file system puts the T10S matrix back
  with /etc/udev/hwdb.d/61-sensor-t10s.hwdb.

## Volume keys details

- The two buttons beside the power key pull the LRADC input to about 0.64 V (volume up) and 1.07 V (volume
  down), measured on the tablet; idle is the full scale, 1.35 V (3/4 of the 1.8 V vref). The vendor device tree
  gives 646 and 1008 mV.
- The volume down button makes a clean contact: the input goes straight to 1.07 V and stays there.
- The volume up button often does not: the input falls slowly from 1.35 V, through 1.07 V, and a light press
  may stop at 0.9-1.0 V, or touch about 1.07 V for a sample or two and go back. Sometimes it does not make
  contact at all.
- The mainline driver takes the key from one sample right after the press starts, so volume up was often
  reported as volume down. kernel/patches 0008 adds the device tree property
  `allwinner,lowest-voltage-while-held`: the driver reads every sample while the button is held and judges the
  press by the lowest voltage. Volume up is reported as soon as it is reached; volume down only if the input
  stayed at it for 20 ms, else the press is dropped. A release is reported after 40 ms without a new press,
  as the contact may bounce when the button is let go.

## Bluetooth details

- UART1 on PG6 (TX), PG7 (RX), PG8 (RTS), PG9 (CTS). The controller's reset is PM2 (shared with the Wi-Fi
  power sequence), bt_wake PM3, host_wake PM4 (both unused).
- aic8800_bsp loads the Bluetooth patch over SDIO when Wi-Fi starts and tells the controller its UART speed
  and flow control. At its default of 1.5 Mbit/s the controller answers short HCI commands but loses any
  command longer than about 160 bytes sent back to back: it does not hold the host off with RTS, even with
  the UART's automatic flow control on. Sent in 32-byte pieces with a pause, long commands work. 921600 cannot
  be made from the 24 MHz UART clock (it comes out as 750000). At 115200 everything works, so the build sets
  that.
- The controller reports an address of its own, not the one Android uses (bt_mac in the vendor device
  tree).
