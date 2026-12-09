#!/system/bin/sh
# SPDX-License-Identifier: MIT
# Run on the SGIN T10S under Android, as root: make the next boot start Linux from the microSD card.
#
# The boot ROM starts from the microSD card only when it finds a valid boot0 header ("TOC0.GLH") on it.
# The Linux side (t10s-boot-android) turns the card off by changing the first byte of both boot0 copies
# (byte 8192 and byte 131072) to "X". This script changes them back to "T" and reboots.
# Nothing on the internal eMMC is written.
#
# usage (from a computer):  adb push t10s-boot-linux.sh /data/local/tmp/
#                           adb shell su -c 'sh /data/local/tmp/t10s-boot-linux.sh'
#        add --no-reboot to only change the card.
set -e
DEV=
for d in /sys/block/mmcblk*; do
	if [ "$(cat $d/device/type 2>/dev/null)" = SD ]; then
		DEV=/dev/block/${d##*/}
		break
	fi
done
if [ -z "$DEV" ]; then
	echo "no microSD card found, nothing written" >&2
	exit 1
fi
for off in 8192 131072; do
	head=$(dd if=$DEV bs=1 skip=$off count=8 2>/dev/null)
	case "$head" in
	TOC0.GLH|XOC0.GLH) ;;
	*) echo "unexpected data at byte $off of $DEV: not a boot0 header, nothing written" >&2; exit 1 ;;
	esac
done
for off in 8192 131072; do
	printf T | dd of=$DEV bs=1 seek=$off conv=notrunc 2>/dev/null
done
sync
echo 3 > /proc/sys/vm/drop_caches
for off in 8192 131072; do
	echo "byte $off of $DEV: $(dd if=$DEV bs=1 skip=$off count=8 2>/dev/null)"
done
[ "$1" = --no-reboot ] && exit 0
echo "rebooting into Linux"
reboot
