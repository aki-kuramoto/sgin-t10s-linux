# Rooting Android on the SGIN T10S

This is how Android 14 on the tablet used here was rooted, with Magisk, through the A523's FEL (USB boot) mode. No
fastboot unlock command is needed, and userdata was kept (apps, accounts and settings stayed).

You need root to dump your tablet's boot chain for the microSD card ([install.md](install.md)). The Secure
Storage unlock step below is needed too: the card route depends on it.

The procedure is [A523-root](https://github.com/chrislennon/A523-root)'s, with the changes below for this
tablet.

Tools used: [A523-root](https://github.com/chrislennon/A523-root) (its tools/emmc-tool.sh, fel-emmc.bin and
unlock-bootloader.py), [xfel](https://github.com/xboot/xfel) 1.4.0, an arm-none-eabi toolchain to build
fel-emmc.bin, and [Magisk](https://github.com/topjohnwu/Magisk) v30.7. The host was a Mac; Linux works the same.

## 1. Prepare

- Build xfel and put it on the PATH.
- Clone A523-root and build `tools/fel-emmc.bin` (`cd tools && make fel-emmc.bin`).
- Download the Magisk APK.
- Turn on USB debugging in Android's developer options, and connect the tablet by USB.

## 2. Enter FEL and back up

```
adb reboot efex            # the tablet enters FEL; "xfel version" should report the A523
cd A523-root/tools
./emmc-tool.sh gpt         # prints the partition table: note the start sector of init_boot_a
./emmc-tool.sh read 12288 256 secure_storage_original.bin
./emmc-tool.sh dump init_boot_a init_boot_a_original.img
./emmc-tool.sh dump env_a env_a_original.bin
./emmc-tool.sh dump vbmeta_a vbmeta_a_original.bin
```

- Check the Secure Storage dump with `python3 unlock-bootloader.py dump secure_storage_original.bin`: the
  magic, the item CRCs, your serial number and MAC addresses should show up.
- Keep these files, and their SHA-256 sums, somewhere safe. There is no public firmware for this tablet: they
  are what you restore from.
- `xfel reset` starts Android again.

## 3. Patch init_boot with Magisk

Install the Magisk APK on the tablet and patch `init_boot_a_original.img`, either in the Magisk app, or on the
command line with the `boot_patch.sh` in the APK:

- From the APK, take `lib/arm64-v8a/*.so` and `assets/boot_patch.sh`, `assets/util_functions.sh`, and
  `assets/stub.apk`. Rename `libmagiskboot.so` to `magiskboot`, `libmagisk.so` to `magisk`,
  `libmagiskinit.so` to `magiskinit` and `libinit-ld.so` to `init-ld`.
- Use `assets/stub.apk` (about 68 KB) as stub.apk, not the whole Magisk APK: with the whole APK the ramdisk
  grows to about 12 MB and no longer fits the 8 MiB init_boot_a partition.
- Run it on the tablet, as the shell user (no root is needed): push these files and the image, run the
  script, and pull the result back to the host:

  ```
  adb shell mkdir -p /data/local/tmp/magisk
  adb push magiskboot magisk magiskinit init-ld boot_patch.sh util_functions.sh stub.apk \
      init_boot_a_original.img /data/local/tmp/magisk/
  adb shell 'cd /data/local/tmp/magisk && ASH_STANDALONE=1 sh boot_patch.sh init_boot_a_original.img'
  adb pull /data/local/tmp/magisk/new-boot.img init_boot_a_patched.img
  ```

## 4. Write in FEL

This writes the eMMC: init_boot_a and the Secure Storage, which holds the device keys. Have the backups from
step 2 and their SHA-256 sums before you start.

```
adb reboot efex
./emmc-tool.sh flash init_boot_a init_boot_a_patched.img     # check that the read-back SHA-256 matches
python3 unlock-bootloader.py patch secure_storage_original.bin secure_storage_unlocked.bin
python3 unlock-bootloader.py verify secure_storage_unlocked.bin
./emmc-tool.sh write 12288 secure_storage_unlocked.bin
xfel reset
```

The unlock adds two items (fastboot_status_flag, device_unlock) to Secure Storage. Note: on this tablet the
stock U-Boot does not read them as written (their map length is 3996, U-Boot wants exactly 3176), so the eMMC
boot still reports "locked" and "green", and rooted Android works anyway. The microSD card gets a copy with
the length fixed (tools/sd/mkcard.py), which is what makes U-Boot start an unsigned Linux boot image from the
card. The eMMC copy is left as it is.

## 5. Finish

- On the first boot the log says "Magisk environment incomplete": that is normal. Open the Magisk app, allow
  notifications, and accept the additional setup and its reboot.
- In the Magisk app, under Superuser, allow `com.android.shell`, so that `adb shell su -c id` returns uid=0.

## Notes

- The boot chain itself (boot0, U-Boot) is not changed. The stock U-Boot started the Magisk-patched
  init_boot even while it reported the device as locked.
- FEL's fastboot is limited ("secure mode, fastboot limited used"): `flashing unlock` is not implemented.
- On the tablet used here, `su` was at `/debug_ramdisk/su` for a non-interactive `adb shell` in some situations; if
  `adb shell su -c ...` fails, try that path.
