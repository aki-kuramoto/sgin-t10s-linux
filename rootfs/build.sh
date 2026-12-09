#!/bin/bash
# SPDX-License-Identifier: MIT
# Build the root file system: Debian 12 (bookworm, arm64) with systemd, NetworkManager and OpenSSH, plus the
# kernel modules and Wi-Fi firmware from kernel/build.sh, as an ext4 image for the "rootfs" partition.
#
# usage: rootfs/build.sh <kernel build output (with modules/)> <output directory> [size in MiB, default 2048]
# Needs Docker with arm64 containers (an arm64 host, or binfmt/QEMU) and --privileged (for the chroot mounts).
# On the first boot the file system grows to fill the partition, and the machine-id and SSH host keys are made.
#
# Login: user "t10s", password "t10s" (you must change it at the first login; the user can use sudo).
# root has no password login.
set -e -o pipefail
KOUT=$(cd "$1" && pwd)
OUT=$2
MB=${3:-2048}
HERE=$(cd "$(dirname "$0")" && pwd)
[ -d "$KOUT/modules/lib/modules" ] || { echo "no $KOUT/modules/lib/modules: run kernel/build.sh first"; exit 1; }
mkdir -p "$OUT"
OUT=$(cd "$OUT" && pwd)
docker run --rm --privileged --platform linux/arm64 -v "$OUT":/out -v "$KOUT/modules":/mod:ro -v "$HERE/files":/files:ro \
	-e MB="$MB" debian:bookworm bash -c '
set -e
export DEBIAN_FRONTEND=noninteractive
apt-get update -q
apt-get install -y -q --no-install-recommends e2fsprogs debootstrap >/dev/null
debootstrap --variant=minbase --include=systemd-sysv,udev,kmod,iproute2,procps,util-linux,e2fsprogs \
	bookworm /r http://deb.debian.org/debian >/out/debootstrap.log 2>&1 || { tail -30 /out/debootstrap.log; exit 1; }
# Second stage in a chroot: polkitd (pulled in by NetworkManager) does not configure inside debootstrap.
# No services are started (policy-rc.d).
mount -t proc proc /r/proc; mount -t sysfs sys /r/sys; mount --bind /dev /r/dev; mount --bind /dev/pts /r/dev/pts
printf "#!/bin/sh\nexit 101\n" > /r/usr/sbin/policy-rc.d; chmod 755 /r/usr/sbin/policy-rc.d
chroot /r apt-get install -y -q --no-install-recommends systemd-timesyncd dbus iputils-ping less vim-tiny nano file \
	sudo bash-completion network-manager wpasupplicant iw wireless-regdb openssh-server ca-certificates curl python3 \
	i2c-tools evtest libdrm-tests fbset kbd console-setup-linux locales tzdata bluez iio-sensor-proxy >/out/apt.log 2>&1 || { tail -30 /out/apt.log; exit 1; }
# OpenGL ES on the Mali-G57 (panfrost): Mesa 22.3 of bookworm does not drive this GPU, the one in
# bookworm-backports (25.0) does.
echo "deb http://deb.debian.org/debian bookworm-backports main" > /r/etc/apt/sources.list.d/backports.list
chroot /r apt-get update -q >>/out/apt.log 2>&1
chroot /r apt-get install -y -q --no-install-recommends -t bookworm-backports libgl1-mesa-dri libegl-mesa0 \
	libgbm1 libglx-mesa0 mesa-libgallium >>/out/apt.log 2>&1 || { tail -30 /out/apt.log; exit 1; }
chroot /r apt-get install -y -q --no-install-recommends kmscube mesa-utils >>/out/apt.log 2>&1 || { tail -30 /out/apt.log; exit 1; }
rm -f /r/usr/sbin/policy-rc.d
# Per-device identity is made on the first boot: SSH host keys (t10s-ssh-hostkeys.service) and the
# machine-id (systemd). The stable Wi-Fi MAC address is derived from the machine-id.
rm -f /r/etc/ssh/ssh_host_*
: > /r/etc/machine-id; [ -L /r/var/lib/dbus/machine-id ] || rm -f /r/var/lib/dbus/machine-id
umount /r/dev/pts /r/dev /r/sys /r/proc

# Kernel modules and firmware
K=$(ls /mod/lib/modules)
mkdir -p /r/usr/lib/modules /r/usr/lib/firmware
cp -a /mod/lib/modules/$K /r/usr/lib/modules/
cp -a /mod/lib/firmware/. /r/usr/lib/firmware/
chroot /r depmod -a $K

# Configuration
cp -a --no-preserve=ownership /files/. /r/
chmod 755 /r/usr/local/sbin/*
# Our udev hwdb entries (the accelerometer mount matrix).
chroot /r systemd-hwdb update
echo sgin-t10s > /r/etc/hostname
printf "127.0.0.1\tlocalhost\n127.0.1.1\tsgin-t10s\n::1\t\tlocalhost ip6-localhost ip6-loopback\n" > /r/etc/hosts
echo "PARTLABEL=rootfs / ext4 defaults,noatime 0 1" > /r/etc/fstab
chroot /r systemctl enable t10s-hw-init.service t10s-growfs.service t10s-ssh-hostkeys.service t10s-bluetooth.service \
	systemd-timesyncd.service NetworkManager.service ssh.service >/dev/null 2>&1
# systemd does not start a getty on the USB serial console (ttyGS0) by itself.
chroot /r systemctl enable serial-getty@ttyGS0.service >/dev/null 2>&1
sed -i "s/^# *en_US.UTF-8/en_US.UTF-8/" /r/etc/locale.gen && chroot /r locale-gen >/dev/null
echo "LANG=en_US.UTF-8" > /r/etc/default/locale

# Users
chroot /r useradd -m -s /bin/bash -G sudo,netdev,video,render,input,plugdev,bluetooth t10s
echo "t10s:t10s" | chroot /r chpasswd
chroot /r chage -d 0 t10s
chroot /r passwd -l root >/dev/null

apt-get clean; chroot /r apt-get clean; rm -rf /r/var/lib/apt/lists/*
du -sh /r
mkfs.ext4 -q -L rootfs -d /r /out/rootfs.img ${MB}M
'
shasum -a 256 "$OUT/rootfs.img" 2>/dev/null || sha256sum "$OUT/rootfs.img"
