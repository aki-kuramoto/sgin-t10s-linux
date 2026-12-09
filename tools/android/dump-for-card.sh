#!/system/bin/sh
# SPDX-License-Identifier: MIT
# Run on the SGIN T10S under rooted Android: copy what tools/sd/mkcard.py needs from the internal eMMC.
# It only reads the eMMC.
#
#   adb push dump-for-card.sh /data/local/tmp/
#   adb shell su -c 'sh /data/local/tmp/dump-for-card.sh'
#   adb pull /data/local/tmp/t10s-dumps
#   adb shell su -c 'rm -r /data/local/tmp/t10s-dumps'
#
# Output (/data/local/tmp/t10s-dumps): pregpt.img (eMMC sectors 0-73727: boot0, Secure Storage, U-Boot, GPT),
# env_a.bin, bootloader_a.img, boot_a.img, vendor_boot_a.img, dtbo_a.img, misc.img, vbmeta_a.img,
# vbmeta_system_a.img, vbmeta_vendor_a.img,
# SHA256SUMS.
# These files contain your tablet's device keys and serial number (Secure Storage): keep them private.
set -e
OUT=/data/local/tmp/t10s-dumps
EMMC=
for d in /sys/block/mmcblk*; do
	if [ "$(cat $d/device/type 2>/dev/null)" = MMC ]; then
		EMMC=/dev/block/${d##*/}
		break
	fi
done
[ -n "$EMMC" ] || { echo "no eMMC found" >&2; exit 1; }
mkdir -p $OUT
chmod 700 $OUT
dd if=$EMMC of=$OUT/pregpt.img bs=512 count=73728 2>/dev/null
for p in env_a bootloader_a boot_a vendor_boot_a dtbo_a misc vbmeta_a vbmeta_system_a vbmeta_vendor_a; do
	src=/dev/block/by-name/$p
	[ -e $src ] || { echo "no partition $p" >&2; exit 1; }
	case $p in env_a) f=$OUT/env_a.bin ;; *) f=$OUT/$p.img ;; esac
	dd if=$src of=$f bs=1M 2>/dev/null
done
cd $OUT
sha256sum * > SHA256SUMS
chmod 600 *
# adb pull runs as the shell user, not root: without this it pulls nothing (and says so only as "0 files pulled").
chown -R shell:shell $OUT
ls -l $OUT
head -c 8200 pregpt.img | tail -c 8 | grep -q TOC0.GLH && echo "boot0 header found" || echo "WARNING: no boot0 header at byte 8192"
