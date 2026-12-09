# How the tablet boots Linux from the microSD card

The method (the stock U-Boot kept, its environment changed to start mainline Linux in an Android boot image) is
the one [jeazans-c107-linux](https://github.com/LarzVader/jeazans-c107-linux) uses on another A523 tablet, where
Linux boots from the eMMC. Here a microSD card carries the stock boot chain and Linux. What follows is how it
works on the SGIN T10S.

## The stock boot chain

```
boot ROM -> boot0 (TOC0: DRAM init) -> BL31 + OP-TEE + U-Boot (TOC1) -> Android boot image
```

All stages up to U-Boot are signed by the vendor. They live outside the GPT, in the first 36 MiB of the eMMC
(boot0 at byte 8192 and a second copy at byte 131072, Secure Storage at sector 12288, TOC1 after that). This
project does not replace any of them. It uses them unchanged, from the microSD card.

## Starting from the card

The A523 boot ROM looks at the microSD card before the eMMC. If the card has a valid boot0 header
("TOC0.GLH" at byte 8192 or 131072), the whole chain runs from the card, and the stock U-Boot then reads its
environment and partitions from the card as well.

So the card carries:

| Where | What | From |
| --- | --- | --- |
| First 36 MiB | boot0, Secure Storage, TOC1 (U-Boot, BL31, OP-TEE) | a copy of your tablet's eMMC, with one fix in Secure Storage (below) |
| GPT | the eMMC's partition table, rebuilt for the card's size, with a "rootfs" partition added | tools/sd/mkcard.py |
| bootloader_a, boot_a, vendor_boot_a, dtbo_a, misc, vbmeta_a, vbmeta_system_a, vbmeta_vendor_a | files U-Boot reads: logo and warning images, slot selection (misc selects the "_a" slot, so U-Boot uses env_a), the vbmeta chain. Without vendor_boot_a and dtbo_a, U-Boot stops at the boot logo | copies of your tablet's partitions |
| env_a | the U-Boot environment | your tablet's env_a, changed by tools/mkenv.py |
| boot_b | the Linux boot image (kernel, device tree) | kernel/build.sh |
| init_boot_a | an empty ramdisk | tools/sd/mkcard.py |
| rootfs | Debian | rootfs/build.sh |

## The U-Boot environment

The stock U-Boot runs `bootcmd`. tools/mkenv.py sets:

```
bootcmd=run t10s_boot
t10s_boot=run t10s_try; efex
t10s_try=sunxi_flash read 50000000 boot_b; fdt move <DTB in the image> b1e1ce50 30000; bootm 50000000
```

- The stock U-Boot gives the kernel its own device tree (at 0xb1e1ce50), not the one in the boot image.
  `fdt move` copies ours over it first.
- U-Boot passes the ramdisk from init_boot_a, not the one in the boot image. That is why init_boot_a holds an
  empty ramdisk: the kernel's built-in initramfs does the work.
- The kernel command line is built into the kernel (U-Boot's bootargs are ignored).
- On failure, U-Boot enters FEL mode (`efex`), a dark screen. Hold the power key to switch off.

## Verified boot and the unlock state

The stock U-Boot verifies the boot image unless the device is unlocked. It reads the lock state from
Secure Storage. A523-root's unlock tool writes its two unlock items with the map length 3996, the length its
format notes give for every item (as on the tablet it was made on). On this tablet the 13 stock items have 3176, and this U-Boot
only reads items whose map length is exactly 3176. So it does not see them and
treats the device as locked: with the card, that ends on a red warning screen. tools/sd/mkcard.py changes the
two lengths to 3176 on the copy on the card (not on the eMMC). U-Boot then treats the device as unlocked
and starts the unsigned Linux boot image.

## Linux

The kernel's built-in initramfs (kernel/initramfs/init) waits for the GPT partition named "rootfs", mounts it
and starts systemd. If that fails, it starts a shell on the screen and on the USB serial port.

## Choosing Android or Linux

The boot ROM only starts from the card if the boot0 header is valid. Changing the first byte of both copies
from "T" to "X" makes the boot ROM skip the card, and Android starts from the eMMC:

- From Linux: `sudo t10s-boot-android` (writes "X", reboots).
- From Android (root): tools/android/t10s-boot-linux.sh (writes "T", reboots).
- Or take the card out.
