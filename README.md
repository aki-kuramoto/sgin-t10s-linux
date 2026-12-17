# Mainline Linux on the SGIN T10S tablet (Allwinner A523)

Debian 12 with mainline Linux v7.3.8 on the SGIN T10S, a 10.1 inch Android 14 tablet with the Allwinner A523
(sun55i). Linux runs from a microSD card. The internal eMMC (Android) is not changed by anything here, apart
from rooting Android once, which you need to make the card (see [docs/rooting.md](docs/rooting.md)).

The tablet starts Linux when the card is inserted and Android when it is not. You can also switch from either
side without taking the card out.

## Status

| Part | Status | Notes |
| --- | --- | --- |
| Boot from microSD | Works | Stock boot ROM and stock U-Boot, started from a copy of your own boot chain on the card. |
| Display | Works | MIPI DSI panel (800x1280, used as 1280x800 landscape) with the mainline sun4i-drm driver and patches for the A523. |
| Touch screen | Works | Chipone ICNL9951R (TDDI), small out-of-tree driver. |
| GPU (Mali-G57) | Works | Mainline panfrost driver with the PCK-600 power domains. OpenGL ES 3.1 with Mesa 25.0 from bookworm-backports (bookworm's own Mesa 22.3 does not drive this GPU). kmscube runs at 60 fps. |
| Bluetooth | Works | AIC8800D80 on UART1 at 115200 bit/s (t10s-bluetooth.service, btattach). A Bluetooth LE mouse (Logitech M650 L) pairs, works and reconnects after a reboot. Audio not tested (too slow for it). Faster speeds lose long HCI commands. |
| Backlight (brightness) | Works | Out-of-tree PWM driver and pwm-backlight, /sys/class/backlight/backlight (0 to 100). 0 is off; 1 is very dim. Turned off when the screen is blanked. |
| Accelerometer | Works | Silan SC7A20 with the mainline st_accel driver (iio). iio-sensor-proxy reports all four orientations correctly (`monitor-sensor`). |
| Wi-Fi | Works | AIC8800D80 on SDIO, with AICSemi's driver and firmware as packaged by radxa-pkg/aic8800. NetworkManager. |
| Battery | Works | AXP717 PMIC: capacity, voltage, charging status in /sys/class/power_supply. |
| USB serial console | Works | The USB-C port is a USB gadget serial port (ttyGS0) with a login prompt. |
| Volume keys | Works | Mainline sun4i-lradc-keys with a patch, KEY_VOLUMEUP and KEY_VOLUMEDOWN. The volume up button sometimes does not make contact; such a press is lost rather than reported as volume down. |
| Power key | Detected, not tested | The PMIC input device (axp20x-pek) is there. |
| Reboot | Works | Through the watchdog. |
| Audio | Not started | |
| Cameras | Not started | |
| Other sensors | Not started | The vendor device tree lists alternatives for the accelerometer only; nothing else has been found yet. |
| Suspend | Not started | |
| USB host | Not started | |

## What you need

- An SGIN T10S. Check that the Android build is the one described in [docs/hardware.md](docs/hardware.md).
- A microSD card of 16 GB or more (32 GB recommended).
- A computer with an arm64 Docker (for example an Apple silicon Mac) to build, and a card reader on a Linux
  machine to write the card.
- Root on the tablet's Android ([docs/rooting.md](docs/rooting.md)).

There is no ready-made card image. The card must carry a copy of your own tablet's boot chain, which contains
data unique to your tablet, and the stock boot loader is not ours to redistribute.

## Documents

- [docs/hardware.md](docs/hardware.md): the hardware and what is known about it.
- [docs/boot.md](docs/boot.md): how the tablet boots Linux from the card.
- [docs/rooting.md](docs/rooting.md): how Android on this tablet was rooted.
- [docs/install.md](docs/install.md): building and writing the card, first boot, switching between Linux and Android.

## Repository

| Path | What |
| --- | --- |
| kernel/patches | Patches for Linux v7.3.8 (display, D-PHY, SDIO, watchdog, volume keys). |
| kernel/config | The kernel configuration. |
| kernel/drivers | Out-of-tree panel, touch and PWM drivers. |
| kernel/initramfs | The small built-in init that finds the rootfs partition and starts systemd. |
| kernel/build.sh, kernel/Dockerfile | Builds the kernel, modules, Wi-Fi driver, device tree and boot image. |
| dts | The device tree. |
| rootfs | Builds the Debian root file system image. |
| tools | Boot image and U-Boot environment tools, microSD card tools, the Android-side switch script. |

## Warnings

- Rooting writes to the eMMC twice: the init_boot partition and the Secure Storage (the device keys). A mistake
  in either can leave Android unable to start. Keep the backups described in docs/rooting.md, with their
  SHA-256 sums: there is no public firmware for this tablet to restore from.
- The microSD card holds a copy of your tablet's Secure Storage (device keys). Do not give the card or its image
  to anyone.
- Everything here was tested on one tablet only.

## Acknowledgements

This work stands on what others found and published. Thank you.

The approach, and where it came from:

- [LarzVader/jeazans-c107-linux](https://github.com/LarzVader/jeazans-c107-linux) runs near-mainline Linux
  (postmarketOS) on another A523 tablet (Jeazans C107) by the same method: the stock U-Boot kept, its
  environment rewritten to start an Android boot image v2. There Linux boots from the eMMC, and a rescue microSD
  card carries the stock boot chain and the partitions U-Boot reads. The microSD route here was already being
  prepared when that work was found. It confirmed the method, showed that the card also needs the rest of the
  vbmeta chain (vbmeta_system, vbmeta_vendor), and pointed to the 0xb6000000 memory reservation now in the
  device tree. The tools here (bootimg.py, mkenv.py, mkcard.py) are separate code.
- [chrislennon/A523-root](https://github.com/chrislennon/A523-root) gave the FEL eMMC tools, the Secure
  Storage unlock and the description of the Secure Storage format that mkcard.py relies on. The rooting
  procedure in docs/rooting.md is A523-root's with [Magisk](https://github.com/topjohnwu/Magisk); FEL access
  is with [xfel](https://github.com/xboot/xfel).
- [MidG971/trimui_smart_pro_s](https://github.com/MidG971/trimui_smart_pro_s) (Midgy BALON), mainline Linux for the TrimUI
  Smart Pro S (also A523), explained the A523 display engine (DE33), TCON-LCD, DSI and D-PHY, and their
  pitfalls. The DE-to-TCON mux register in kernel/patches 0003 was named and confirmed from it, and patches
  0002-0004 add the same mixer, TCON-LCD and DSI compatibles as its patches.
- [ut-slayer/orangepi-4a-mainline](https://github.com/ut-slayer/orangepi-4a-mainline) (Juan Manuel López
  Carrillo) published the A523 display patches that the above draws on (based on the minimyth2 series by
  Justin Suess and Jernej Škrabec, plus López Carrillo's own A523 fixes), and, in a
  [gist](https://gist.github.com/ut-slayer/046cf929891c61861a136d34935c6a9e) linked from its issue #11,
  register values of a working DSI setup on the TrimUI Smart Pro S.
- The touch protocol was learned from Chipone's GPL touch driver (cts_tcs.c), as ported to mainline by Kevin
  Kreiser ([kevinkreiser/chipone_tddi](https://github.com/kevinkreiser/chipone_tddi), from Motorola's
  chipone_tddi_mmi_v2). kernel/drivers/chipone-tcs is new code that speaks that protocol.
- The SoC part of the device tree here comes from Linux's sun55i-a523.dtsi, written by Andre Przywara (Arm
  Ltd) and extended by Chen-Yu Tsai and others, who also did much of Linux's A523 support.
- The same watchdog fix as kernel/patches 0007 was made earlier by Juan Manuel López Carrillo in
  ut-slayer/orangepi-4a-mainline, and MidG971/trimui_smart_pro_s carries it too; this project arrived at the
  same change on its own and learned of theirs afterwards.
- kernel/drivers/pwm-sun55i follows the PWM registers of the Allwinner D1/T113 user manuals. Aleksandr
  Shubin's pwm-sun20i driver (posted for mainline) drives the same block; the driver here is separate code.
- The [linux-sunxi](https://linux-sunxi.org) community's wiki was the reference for the boot ROM, FEL, TOC0
  and the A523 in general.

What the build uses (downloaded, not included here): Linux, AICSemi's AIC8800 Wi-Fi and Bluetooth driver
and firmware as packaged by [radxa-pkg/aic8800](https://github.com/radxa-pkg/aic8800), Debian packages and
busybox.

The board values (pins, regulators, panel timings, button voltages and so on) were read from this tablet's
vendor device tree and its stock U-Boot, and by measuring on the tablet. The panel's init sequence is the
vendor's; it is not in this repository, and tools/panel-init-table.py takes it from your own tablet.

If you see your work used here without credit, or credited wrongly, please open an issue.

## License

- Everything in this repository is under the MIT license (LICENSE), except as below.
- kernel/patches: each patch is under the license of the Linux file it changes (GPL-2.0-only or
  GPL-2.0-or-later, as that file states; both use the text in LICENSES/GPL-2.0-only.txt).
- kernel/config: GPL-2.0-only, as a configuration of Linux.
- kernel/drivers: dual-licensed, GPL-2.0-only or MIT, at your option.
- dts: dual-licensed, GPL-2.0-only or MIT, at your option, as Linux's sun55i-a523.dtsi it is based on. It keeps
  that file's copyright line.
- Each source file, apart from the patches, states its license with an SPDX-License-Identifier line. The license
  texts are in LICENSES/.
- Not included, and not covered by these licenses: anything taken from your tablet (the boot chain, the
  partitions, the panel's init sequence), and what the build downloads (Linux, the AIC8800 driver and
  firmware, Debian packages), which keep their own licenses.
