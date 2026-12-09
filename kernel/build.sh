#!/bin/bash
# SPDX-License-Identifier: MIT
# Build everything that goes on the boot partition and the kernel side of the root file system:
#   - Linux v7.3.8 with kernel/patches and kernel/config/sgin-t10s.config, with a small built-in
#     initramfs (kernel/initramfs/init + busybox) that mounts the "rootfs" partition and starts systemd
#   - the kernel modules
#   - the out-of-tree panel, touch and PWM drivers (kernel/drivers)
#   - the AIC8800 Wi-Fi driver and firmware (radxa-pkg/aic8800, pinned commit)
#   - the device tree (dts/) and the Android boot image (boot.img) that the stock U-Boot starts
#
# Run inside the container from kernel/Dockerfile, with the repository mounted at /repo and an
# output directory at /out:
#   docker build --platform linux/arm64 -t t10s-kbuild kernel
#   docker run --rm --platform linux/arm64 -v "$PWD":/repo:ro -v "$PWD/out":/out -v t10s-work:/work t10s-kbuild bash /repo/kernel/build.sh
# (the named volume t10s-work keeps the sources between runs)
#
# Input in /out: panel_init_table.h, made from your own tablet's boot chain by tools/panel-init-table.py
# (the panel's init sequence is the vendor's and is not in this repository).
#
# Output in /out: boot.img, Image, sun55i-a523-sgin-t10s.dtb, modules/ (lib/modules and lib/firmware,
# ready to copy into the root file system), kernel.release.
set -e -o pipefail
[ -f /out/panel_init_table.h ] || {
	echo "missing /out/panel_init_table.h: run tools/panel-init-table.py on your pregpt.img first (docs/install.md)" >&2
	exit 1
}
LINUX_TAG=v7.3.8
AIC_REPO=https://github.com/radxa-pkg/aic8800
AIC_COMMIT=5562c254b0231be34588dc608ec28c4f1d613285
R=/repo
J=$(nproc)
# An empty LOCALVERSION keeps the patched (dirty) git tree out of the kernel release name:
# it is just <version>-t10s (CONFIG_LOCALVERSION).
export LOCALVERSION=

# --- kernel source ---
if [ ! -d /work/linux/.git ]; then
	git clone --depth 1 --branch $LINUX_TAG https://git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git /work/linux
fi
cd /work/linux
git checkout -q -- . && git clean -qfdx -e .config
for p in $R/kernel/patches/*.patch; do
	echo "applying $(basename $p)"
	git apply "$p"
done

# --- built-in initramfs ---
rm -rf /work/initramfs && mkdir -p /work/initramfs
cp $R/kernel/initramfs/init /work/initramfs/init
cp /bin/busybox /work/initramfs/busybox
chmod 755 /work/initramfs/init /work/initramfs/busybox
cat > /work/linux/initramfs.list <<EOF
dir /dev 0755 0 0
nod /dev/console 0600 0 0 c 5 1
dir /proc 0755 0 0
dir /sys 0755 0 0
dir /tmp 1777 0 0
dir /t10s 0755 0 0
dir /t10s/bin 0755 0 0
file /t10s/init /work/initramfs/init 0755 0 0
file /t10s/bin/busybox /work/initramfs/busybox 0755 0 0
EOF

# --- kernel and modules ---
cp $R/kernel/config/sgin-t10s.config .config
make olddefconfig > /dev/null
make -j$J Image modules > /work/kbuild.log 2>&1 || { tail -40 /work/kbuild.log; exit 1; }
KREL=$(cat include/config/kernel.release)
rm -rf /out/modules && mkdir -p /out/modules
make modules_install INSTALL_MOD_PATH=/out/modules INSTALL_MOD_STRIP=1 > /dev/null
rm -f /out/modules/lib/modules/$KREL/build /out/modules/lib/modules/$KREL/source

# --- out-of-tree panel, touch and PWM drivers ---
for d in panel-icnl9951r chipone-tcs pwm-sun55i; do
	rm -rf /work/ext/$d && mkdir -p /work/ext && cp -r $R/kernel/drivers/$d /work/ext/
	[ $d != panel-icnl9951r ] || cp /out/panel_init_table.h /work/ext/$d/
	make -C /work/linux M=/work/ext/$d modules > /work/ext-$d.log 2>&1 || { tail -30 /work/ext-$d.log; exit 1; }
	mkdir -p /out/modules/lib/modules/$KREL/extra
	cp /work/ext/$d/*.ko /out/modules/lib/modules/$KREL/extra/
done

# --- AIC8800 Wi-Fi (SDIO) driver and firmware ---
[ -d /work/aic8800/.git ] || git clone -q $AIC_REPO /work/aic8800
cd /work/aic8800
git checkout -q $AIC_COMMIT
git checkout -q -- . && git clean -qfdx
# Debian packaging patches; the two USB-only ones do not apply to the SDIO driver and are skipped.
while read p; do
	case "$p" in ''|\#*) continue ;; esac
	patch -p1 --forward -s < debian/patches/$p > /dev/null 2>&1 && echo "aic8800: applied $p" || echo "aic8800: skipped $p"
done < debian/patches/series
A=/work/aic8800/src/SDIO/driver_fw/driver/aic8800
# Bluetooth: aic8800_bsp tells the controller which UART speed to use. At the default 1.5 Mbit/s the
# controller loses HCI commands longer than about 160 bytes (it does not hold off the host with RTS),
# and 921600 cannot be made from the 24 MHz UART clock. 115200 works.
sed -i 's/^#define AICBT_UART_BAUD_DEFAULT .*/#define AICBT_UART_BAUD_DEFAULT AICBT_UART_BAUD_115200/' \
	$A/aic8800_bsp/aic_bsp_driver.h
grep -q '^#define AICBT_UART_BAUD_DEFAULT AICBT_UART_BAUD_115200' $A/aic8800_bsp/aic_bsp_driver.h
make -C /work/linux M=$A modules > /work/aic8800.log 2>&1 || { grep -E "error|Error" /work/aic8800.log | head -30; exit 1; }
mkdir -p /out/modules/lib/modules/$KREL/updates /out/modules/lib/firmware/aic8800_fw/SDIO
find $A -name "*.ko" -exec cp {} /out/modules/lib/modules/$KREL/updates/ \;
cp -r /work/aic8800/src/SDIO/driver_fw/fw/. /out/modules/lib/firmware/aic8800_fw/SDIO/
depmod -b /out/modules $KREL

# --- device tree and boot image ---
cd /work/linux
cp arch/arm64/boot/Image /out/Image
dtc -q -I dts -O dtb -o /out/sun55i-a523-sgin-t10s.dtb $R/dts/sun55i-a523-sgin-t10s.dts
# The stock U-Boot loads the boot image at 0x50000000 and, with the env from tools/mkenv.py, moves the
# device tree from where it lands inside the image. bootimg.py checks that the DTB lands at that place.
python3 $R/tools/bootimg.py build --kernel /out/Image --dtb /out/sun55i-a523-sgin-t10s.dtb --out /out/boot.img
echo $KREL > /out/kernel.release
sha256sum /out/boot.img /out/Image
echo "BUILD-OK $KREL"
