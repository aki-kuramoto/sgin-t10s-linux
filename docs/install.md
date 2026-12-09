# Installing Linux on a microSD card

Nothing here writes to the tablet's eMMC. Everything goes on the card, and the tablet starts Android again as
soon as the card is out.

## 0. Before you start

- Root Android and do the Secure Storage unlock, as in [rooting.md](rooting.md).
- A microSD card of 16 GB or more (32 GB recommended). Everything on it is erased.
- A host with Docker that can run arm64 containers (an Apple silicon Mac, or an arm64 Linux machine; an x86
  machine with QEMU binfmt should work but is slow, and was not tested), git, python3 and adb.
- A Linux machine with a card reader to write the card (or a Linux VM that can see the reader).
- Clone this repository and run every command below from its top directory.

## 1. Copy what is needed from your tablet

With Android running (card out) and USB debugging on:

```
adb push tools/android/dump-for-card.sh /data/local/tmp/
adb shell su -c 'sh /data/local/tmp/dump-for-card.sh'
adb pull /data/local/tmp/t10s-dumps
adb shell su -c 'rm -r /data/local/tmp/t10s-dumps'
```

`t10s-dumps/` now holds your tablet's boot chain (pregpt.img), U-Boot environment (env_a.bin) and a few
partitions. They contain your device keys: keep them private. (.gitignore keeps `t10s-dumps/` and `out/` out
of git, so that they are not committed by accident.)

## 2. Take the panel's init sequence from your U-Boot

```
mkdir -p out
python3 tools/panel-init-table.py t10s-dumps/pregpt.img out/panel_init_table.h
```

The panel needs a long init sequence from its vendor. It is not in this repository; your tablet's stock U-Boot
has it, and this copies it into a header for the panel driver.

## 3. Build the kernel and the boot image

```
docker build --platform linux/arm64 -t t10s-kbuild kernel
docker run --rm --platform linux/arm64 -v "$PWD":/repo:ro -v "$PWD/out":/out -v t10s-work:/work t10s-kbuild bash /repo/kernel/build.sh
```

This takes a while the first time (it downloads Linux and the Wi-Fi driver). At the end, `out/` has
`boot.img` and `modules/`, and the build prints a line like

```
dtb offset 0x...: after U-Boot loads the image to 0x50000000, the DTB is at 0x51e6b800 (give this to mkenv.py --dtb-at)
```

Note that address. (`python3 tools/bootimg.py unpack out/boot.img /tmp/x` prints it again.)

## 4. Build the root file system

```
bash rootfs/build.sh out out
```

This makes `out/rootfs.img` (2 GiB; it grows to fill the card on the first boot).

## 5. Make the U-Boot environment

Give the address that step 3 printed (`0x51...`; a wrong one leaves a black screen at boot):

```
python3 tools/mkenv.py --dtb-at <address from step 3> t10s-dumps/env_a.bin out/env_a-linux.bin
```

## 6. Make the card image

Find the size of your card in sectors on the Linux machine with the reader (`sudo blockdev --getsz /dev/sdX`),
then:

```
python3 tools/sd/mkcard.py --sectors <that number> --dumps t10s-dumps \
    --env out/env_a-linux.bin --boot out/boot.img --rootfs out/rootfs.img out/card.img
```

`out/card.img` is a sparse file of the card's full size. To write it from another machine, copy it so that it
stays sparse (`rsync -S`, or `cp --sparse=always` on Linux), or run mkcard.py on the Linux machine itself.

## 7. Write the card

On the Linux machine, with the card in the reader as `/dev/sdX` (check twice: `lsblk`):

```
sudo dd if=out/card.img of=/dev/sdX bs=4M conv=sparse,fsync status=progress
```

`conv=sparse` skips the holes; on a new or erased card that is fine. On a used card, leave it out (then dd
writes zeros over the whole card, which takes longer).

## 8. First boot

1. Turn the tablet off, insert the card, turn it on.
2. After the boot logo, Linux's console text appears (landscape) and then a login prompt. (U-Boot may show its
   orange "unlocked" warning for a few seconds first.)
3. The first boot makes the SSH host keys and the machine-id, and grows the file system.
4. Log in as `t10s` with the password `t10s`, from another computer as below. You are asked to change it at
   once.

The tablet has no keyboard of its own: no on-screen keyboard, and nowhere to plug one in (no USB host yet).
You type on another computer, through the USB serial console: connect the tablet's USB-C port to the computer
and open the serial port (Linux: `/dev/ttyACM0`, macOS: `/dev/cu.usbmodem*`), for example with
`screen /dev/ttyACM0 115200`, then press Enter. (A Bluetooth keyboard paired with `bluetoothctl` may work too;
only a Bluetooth mouse was tried.)

Then connect to Wi-Fi:

```
sudo nmcli device wifi connect "<SSID>" password "<password>"
```

NetworkManager remembers it. The Wi-Fi MAC address (and so the DHCP address) stays the same across boots.
SSH is on: `ssh t10s@<address>`.

## Updating the kernel from Linux

Once Linux runs, a new kernel can be installed from the tablet itself. Copy the new `boot.img` and the
matching `modules/lib/modules/<release>` directory from the build output (`<release>` is in
`out/kernel.release`), then:

```
sudo cp -r modules/lib/modules/<release> /lib/modules/
sudo t10s-install-boot --trial boot.img
sudo reboot
```

`t10s-install-boot` writes the image to the boot_b partition of the card and keeps the device tree address
in the U-Boot environment (env_a) in step with it. With `--trial` the new kernel starts for one boot only:
the current image and env_a are saved in /var/lib/t10s/trial, and the new kernel's initramfs puts them back
early in that boot, before any driver module is loaded. If the new kernel hangs, the watchdog resets the
tablet after about 15 seconds and the previous kernel starts again. If it works, make it permanent:

```
sudo t10s-install-boot boot.img
```

Without `--trial`, a kernel that hangs keeps resetting the tablet. Then put the card in the card reader of the
Linux machine and write a working boot image, with the U-Boot environment made for it (step 5 with the
address printed when that image was built), to the card's boot_b and env_a partitions. Find them by name, on
the card only:

```
lsblk -o NAME,PARTLABEL /dev/sdX
sudo dd if=out/boot.img of=/dev/sdXN conv=fsync          # N: the partition labelled boot_b
sudo dd if=out/env_a-linux.bin of=/dev/sdXM conv=fsync   # M: the partition labelled env_a
```

Do not do this from Android: there, the partitions named boot_b and env_a (/dev/block/by-name/...) are the
eMMC's, not the card's.

## Switching between Linux and Android

- Linux to Android: `sudo t10s-boot-android`. It changes one byte in each of the two boot0 copies on the card
  so the boot ROM skips the card, and reboots.
- Android to Linux (root):

  ```
  adb push tools/android/t10s-boot-linux.sh /data/local/tmp/
  adb shell su -c 'sh /data/local/tmp/t10s-boot-linux.sh'
  ```

- Or remove the card to start Android, and insert it again to start Linux (if the card is set to Linux: after
  `t10s-boot-android` it is not, until `t10s-boot-linux.sh` sets it back).

## If something goes wrong

- Black screen and nothing happens: U-Boot could not start Linux and entered FEL mode. Hold the power key
  until the tablet is off, take the card out, and start Android.
- A red warning instead of the orange one: the Secure Storage on the card is not seen as unlocked. Check that
  mkcard.py printed "3996 -> 3176" (or "already has length 3176") for both items.
- Linux starts but stops with "no partition named rootfs was found": the GPT on the card is not the one from
  mkcard.py (for example, the card's size was different from --sectors).
