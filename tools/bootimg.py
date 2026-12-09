#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build or unpack an Android boot image, header version 2, for the stock U-Boot of the SGIN T10S.

The stock U-Boot reads the boot image to 0x50000000 and starts it with bootm. Version 2 is needed so that
the image can carry its own device tree (with version 3 and later, U-Boot uses the one in vendor_boot).
The stock U-Boot still hands its own device tree to the kernel, so the U-Boot environment made by
tools/mkenv.py first copies the device tree from inside the loaded image over it ("fdt move"). This tool
prints the address that the env needs (0x50000000 + the offset of the DTB in the image).

The built-in initramfs of the kernel does the work, so the ramdisk is normally left out (size 0). The
ramdisk that U-Boot actually passes comes from the init_boot partition, which must hold an empty one
(see docs/boot.md).

  bootimg.py build --kernel Image --dtb t10s.dtb --out boot.img [--ramdisk rd.cpio]
  bootimg.py unpack boot.img outdir

Fixed: page size 2048, header version 2, no second stage, no recovery DTBO. The id is the SHA-1 over each
part and its length (4 bytes, little endian), as AOSP mkbootimg does.
"""
import argparse, hashlib, os, struct, sys

PAGE = 2048
HDR_SIZE = 1660
LOAD_ADDR = 0x50000000
KERNEL_ADDR = 0x40200000
RAMDISK_ADDR = 0x43400000
DTB_ADDR = 0x43300000
TAGS_ADDR = 0x40000100


def pad(b):
    return b + b"\0" * ((-len(b)) % PAGE)


def build(a):
    kernel = open(a.kernel, "rb").read()
    ramdisk = open(a.ramdisk, "rb").read() if a.ramdisk else b""
    dtb = open(a.dtb, "rb").read()
    if dtb[:4] != b"\xd0\x0d\xfe\xed":
        sys.exit("the DTB does not start with the FDT magic")
    image_size = struct.unpack_from("<Q", kernel, 16)[0]
    if KERNEL_ADDR + image_size > DTB_ADDR:
        sys.exit("the kernel (with its BSS) would overlap 0x%x" % DTB_ADDR)
    cmd = a.cmdline.encode()
    if len(cmd) >= 512:
        sys.exit("cmdline too long (must be under 512 bytes)")
    sha = hashlib.sha1()
    for part in (kernel, ramdisk, b"", b"", dtb):  # kernel, ramdisk, second, recovery_dtbo, dtb
        sha.update(part)
        sha.update(struct.pack("<I", len(part)))
    hdr = bytearray(HDR_SIZE)
    hdr[0:8] = b"ANDROID!"
    struct.pack_into("<10I", hdr, 8, len(kernel), KERNEL_ADDR, len(ramdisk), RAMDISK_ADDR,
                     0, 0, TAGS_ADDR, PAGE, 2, 0)
    hdr[64:64 + len(cmd)] = cmd
    hdr[576:576 + 20] = sha.digest()
    struct.pack_into("<IQI", hdr, 1632, 0, 0, HDR_SIZE)
    struct.pack_into("<IQ", hdr, 1648, len(dtb), DTB_ADDR)
    head = pad(bytes(hdr)) + pad(kernel) + pad(ramdisk)
    out = head + pad(dtb)
    open(a.out, "wb").write(out)
    print(f"{a.out}: {len(out)} bytes, kernel {len(kernel)}, ramdisk {len(ramdisk)}, dtb {len(dtb)}")
    print(f"dtb offset 0x{len(head):x}: after U-Boot loads the image to 0x{LOAD_ADDR:x}, "
          f"the DTB is at 0x{LOAD_ADDR + len(head):x} (give this to mkenv.py --dtb-at)")


def unpack(a):
    d = open(a.image, "rb").read()
    if d[:8] != b"ANDROID!":
        sys.exit("not an Android boot image")
    ks, ka, rs, ra, ss, sa, ta, ps, ver, osv = struct.unpack_from("<10I", d, 8)
    if ver != 2 or ps != PAGE:
        sys.exit(f"only header version 2 with 2048-byte pages is handled (version {ver}, page {ps})")
    ros, = struct.unpack_from("<I", d, 1632)
    ds, da = struct.unpack_from("<IQ", d, 1648)
    cmd = d[64:576].rstrip(b"\0").decode()
    os.makedirs(a.outdir, exist_ok=True)
    off = PAGE
    for name, size in (("kernel", ks), ("ramdisk", rs), ("second", ss), ("recovery_dtbo", ros), ("dtb", ds)):
        if name == "dtb":
            print(f"dtb offset 0x{off:x} (at 0x{LOAD_ADDR + off:x} after loading)")
        if size:
            open(os.path.join(a.outdir, name), "wb").write(d[off:off + size])
        off += size + ((-size) % PAGE)
    print(f"kernel {ks} @0x{ka:x}\nramdisk {rs} @0x{ra:x}\nsecond {ss}\nrecovery_dtbo {ros}\n"
          f"dtb {ds} @0x{da:x}\ntags @0x{ta:x}\ncmdline {cmd!r}\nid {d[576:596].hex()}")


def main():
    p = argparse.ArgumentParser()
    sub = p.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("build")
    b.add_argument("--kernel", required=True)
    b.add_argument("--ramdisk")
    b.add_argument("--dtb", required=True)
    b.add_argument("--out", required=True)
    b.add_argument("--cmdline", default="", help="ignored by the kernel (its command line is built in)")
    u = sub.add_parser("unpack")
    u.add_argument("image")
    u.add_argument("outdir")
    a = p.parse_args()
    build(a) if a.cmd == "build" else unpack(a)


if __name__ == "__main__":
    main()
