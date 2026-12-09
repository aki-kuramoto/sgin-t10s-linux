#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Assemble the microSD card image for the SGIN T10S from your own tablet's dumps and the Linux build.

  mkcard.py --sectors N --dumps DIR --env env_a-linux.bin --boot boot.img --rootfs rootfs.img card.img

--sectors  size of your microSD card in 512-byte sectors (Linux: blockdev --getsz /dev/sdX;
           Android: cat /sys/block/mmcblkN/size). The image only fits a card of exactly this size, because the
           backup GPT must be in the last sector.
--dumps    the directory made by tools/android/dump-for-card.sh: pregpt.img (eMMC sectors 0-73727) and the
           partitions bootloader_a, boot_a, vendor_boot_a, dtbo_a, misc, vbmeta_a, vbmeta_system_a,
           vbmeta_vendor_a (.img).
--env      from tools/mkenv.py.   --boot  from kernel/build.sh.   --rootfs  from rootfs/build.sh.

What the image gets:
- sectors 0-73727 of the eMMC (protective MBR, boot0 twice, Secure Storage, U-Boot), with the GPT rebuilt for
  the card: the same partitions at the same places, minus super and userdata (they do not fit), plus a
  partition "rootfs" (Linux file system) from sector 16777216 (8 GiB) to the end of the card.
- the Secure Storage map fix: the two unlock items written by the A523-root unlock tool have the map length
  3996; the stock U-Boot only reads items of length 3176. Both are changed to 3176 and the map CRC is
  recomputed (the items themselves are not changed). See docs/boot.md. The map format is as A523-root's
  docs/secure-storage-format.md describes it (https://github.com/chrislennon/A523-root).
- bootloader_a, boot_a, vendor_boot_a, dtbo_a, misc, vbmeta_a, vbmeta_system_a, vbmeta_vendor_a: copies from
  your tablet. U-Boot reads them (logo and warning images, slot selection, the vbmeta chain). Without
  vendor_boot_a and dtbo_a, U-Boot stops at the boot logo.
- init_boot_a: an empty ramdisk (U-Boot passes init_boot_a's ramdisk to the kernel; ours must be empty).
- env_a, boot_b, rootfs: from the arguments.

The output is a sparse file: unwritten areas are holes, so it takes about as much disk space as the data.
The eMMC is not involved; this only writes the output file.
"""
import argparse, os, struct, sys, uuid, zlib

SECTOR = 512
PREGPT_SECTORS = 73728
ROOTFS_START = 16777216
LINUX_FS = uuid.UUID('0FC63DAF-8483-4772-8E79-3D69D8477DE4')
SS_OFF = 12288 * SECTOR
SS_MAP = 4096
SS_MAGIC = 0x17253948
COPIES = ('bootloader_a', 'boot_a', 'vendor_boot_a', 'dtbo_a', 'misc', 'vbmeta_a', 'vbmeta_system_a',
          'vbmeta_vendor_a')
# An empty gzip-compressed newc cpio archive (only TRAILER!!!).
EMPTY_CPIO_GZ = bytes.fromhex(
    '1f8b08000000000000ff33303730373034200e10ab0e1d38c11821418e9e3eae418a8a8a0ca360500000c7228ac300020000')


def empty_init_boot():
    """Android boot image header version 4 with no kernel and the empty ramdisk (page size 4096)."""
    h = bytearray(4096)
    h[0:8] = b'ANDROID!'
    struct.pack_into('<4I', h, 8, 0, len(EMPTY_CPIO_GZ), 0, 1584)  # kernel, ramdisk, os_version, header size
    struct.pack_into('<I', h, 40, 4)                                  # header version
    rd = EMPTY_CPIO_GZ + b'\0' * (4096 - len(EMPTY_CPIO_GZ))
    return bytes(h) + rd


def fix_ss_map(buf):
    """buf: the first 36 MiB (bytearray). Fix the Secure Storage map and its backup copy in place."""
    m = bytearray(buf[SS_OFF:SS_OFF + SS_MAP])
    if struct.unpack_from('<I', m, 0xff8)[0] != SS_MAGIC:
        sys.exit('no Secure Storage map at sector 12288: is pregpt.img from this tablet?')
    if struct.unpack_from('<I', m, 0xffc)[0] != zlib.crc32(bytes(m[:0xffc])):
        sys.exit('the Secure Storage map CRC does not match')
    if buf[SS_OFF:SS_OFF + SS_MAP] != buf[SS_OFF + SS_MAP:SS_OFF + 2 * SS_MAP]:
        sys.exit('the two Secure Storage map copies differ')
    for name in (b'fastboot_status_flag', b'device_unlock'):
        good = b'\0' + name + b':3176\0'
        bad = b'\0' + name + b':3996\0'
        if m.count(good) == 1:
            print('Secure Storage: %s already has length 3176' % name.decode())
            continue
        if m.count(bad) != 1:
            sys.exit('Secure Storage: %s is missing. Was the unlock step of docs/rooting.md done?' % name.decode())
        i = m.index(bad)
        m[i:i + len(bad)] = good
        print('Secure Storage: %s 3996 -> 3176' % name.decode())
    struct.pack_into('<I', m, 0xffc, zlib.crc32(bytes(m[:0xffc])))
    buf[SS_OFF:SS_OFF + 2 * SS_MAP] = bytes(m) * 2


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--sectors', type=int, required=True)
    p.add_argument('--dumps', required=True)
    p.add_argument('--env', required=True)
    p.add_argument('--boot', required=True)
    p.add_argument('--rootfs', required=True)
    p.add_argument('out')
    a = p.parse_args()
    n_sec = a.sectors
    last_usable = n_sec - 34
    if last_usable <= ROOTFS_START + 2 * 1024 * 1024 * 2:
        sys.exit('the card is too small (at least 16 GB is needed, 32 GB recommended)')

    pre = bytearray(open(os.path.join(a.dumps, 'pregpt.img'), 'rb').read())
    if len(pre) != PREGPT_SECTORS * SECTOR or pre[512:520] != b'EFI PART':
        sys.exit('pregpt.img must be eMMC sectors 0-%d with a GPT' % (PREGPT_SECTORS - 1))
    if pre[8192:8200] != b'TOC0.GLH':
        sys.exit('pregpt.img has no boot0 header at byte 8192')
    hdr = bytes(pre[512:1024])
    ent_lba, n_ent, esz = struct.unpack_from('<QII', hdr, 72)

    # Partition entries of the eMMC that fit on the card (all but super and userdata on this tablet).
    ents = []
    for i in range(n_ent):
        e = pre[ent_lba * SECTOR + i * esz:ent_lba * SECTOR + (i + 1) * esz]
        if e[:16] == b'\0' * 16:
            continue
        first, last = struct.unpack_from('<QQ', e, 32)
        name = e[56:128].decode('utf-16le').rstrip('\0')
        ents.append((name, first, last, bytes(e)))
    keep = [x for x in ents if x[2] < ROOTFS_START and x[0] not in ('super', 'userdata')]
    dropped = [x[0] for x in ents if x not in keep]
    if len(keep) + 1 > n_ent:
        sys.exit('no free GPT entry for rootfs')
    rootfs = bytearray(esz)
    rootfs[0:16] = LINUX_FS.bytes_le
    rootfs[16:32] = uuid.uuid4().bytes_le
    struct.pack_into('<QQQ', rootfs, 32, ROOTFS_START, last_usable, 0)
    rootfs[56:56 + 12] = 'rootfs'.encode('utf-16le')
    keep.append(('rootfs', ROOTFS_START, last_usable, bytes(rootfs)))
    parts = {x[0]: x for x in keep}
    for need in COPIES + ('env_a', 'boot_b', 'init_boot_a'):
        if need not in parts:
            sys.exit('the GPT of pregpt.img has no partition %s' % need)

    # Secure Storage map fix (on the copy only).
    fix_ss_map(pre)

    table = bytearray(n_ent * esz)
    for i, x in enumerate(keep):
        table[i * esz:(i + 1) * esz] = x[3]
    tcrc = zlib.crc32(bytes(table))
    tbl_sectors = (len(table) + SECTOR - 1) // SECTOR

    def header(my_lba, alt_lba, entries_lba):
        h = bytearray(hdr[:92])
        struct.pack_into('<QQQQ', h, 24, my_lba, alt_lba, PREGPT_SECTORS, last_usable)
        struct.pack_into('<Q', h, 72, entries_lba)
        struct.pack_into('<I', h, 88, tcrc)
        struct.pack_into('<I', h, 16, 0)
        struct.pack_into('<I', h, 16, zlib.crc32(bytes(h)))
        return bytes(h) + b'\0' * (SECTOR - 92)

    mbr = bytearray(pre[:512])
    mbr[446:510] = b'\0' * 64
    mbr[446:462] = bytes([0, 0, 2, 0, 0xEE, 0xFF, 0xFF, 0xFF]) + struct.pack('<II', 1, min(n_sec - 1, 0xFFFFFFFF))
    mbr[510:512] = b'\x55\xaa'
    pre[0:512] = mbr
    pre[SECTOR:2 * SECTOR] = header(1, n_sec - 1, 2)
    pre[2 * SECTOR:2 * SECTOR + len(table)] = table

    with open(a.out, 'wb') as img:
        img.truncate(n_sec * SECTOR)
        img.seek(0)
        img.write(pre)

        def put(name, data, label):
            first, last = parts[name][1], parts[name][2]
            if len(data) > (last - first + 1) * SECTOR:
                sys.exit('%s does not fit in %s' % (label, name))
            img.seek(first * SECTOR)
            img.write(data)
            print('  %-16s <- %s (%d bytes)' % (name, label, len(data)))

        for name in COPIES:
            put(name, open(os.path.join(a.dumps, name + '.img'), 'rb').read(), name + '.img')
        put('init_boot_a', empty_init_boot(), '(empty ramdisk)')
        put('env_a', open(a.env, 'rb').read(), a.env)
        put('boot_b', open(a.boot, 'rb').read(), a.boot)
        with open(a.rootfs, 'rb') as r:
            first, last = parts['rootfs'][1], parts['rootfs'][2]
            size = os.path.getsize(a.rootfs)
            if size > (last - first + 1) * SECTOR:
                sys.exit('the rootfs image does not fit')
            img.seek(first * SECTOR)
            while True:
                chunk = r.read(16 << 20)
                if not chunk:
                    break
                if chunk.count(0) == len(chunk):
                    img.seek(len(chunk), 1)
                else:
                    img.write(chunk)
            print('  %-16s <- %s (%d bytes)' % ('rootfs', a.rootfs, size))

        img.seek((n_sec - 1 - tbl_sectors) * SECTOR)
        img.write(table)
        img.seek((n_sec - 1) * SECTOR)
        img.write(header(n_sec - 1, 1, n_sec - 1 - tbl_sectors))
    print('wrote %s: %d sectors; partitions not on the card: %s' % (a.out, n_sec, ', '.join(dropped)))


if __name__ == '__main__':
    main()
