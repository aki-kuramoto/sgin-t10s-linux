#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Make the U-Boot environment (env_a) that makes the stock U-Boot of the SGIN T10S start Linux from boot_b.

Input is your own tablet's env_a (a dump of the env_a partition). The script keeps all of it and only adds:

  bootcmd=run t10s_boot
  t10s_boot=run t10s_try; efex
  t10s_try=sunxi_flash read 50000000 boot_b; fdt move <DTB in the loaded image> b1e1ce50 30000; bootm 50000000

- sunxi_flash read reads from the device the tablet booted from, i.e. the microSD card.
- The stock U-Boot passes its own device tree to the kernel, from 0xb1e1ce50 (0x30000 bytes, just below
  fdtcontroladdr). "fdt move" overwrites it with the device tree inside the boot image, whose address
  tools/bootimg.py prints ("--dtb-at").
- If loading or starting fails, U-Boot enters FEL (USB boot) mode ("efex"): the screen stays dark. Hold the
  power key to turn the tablet off, take out the card and Android starts again.
- Nothing calls saveenv, so the env on the card never changes.

The stock U-Boot's command parser has limits, which are checked: bootcmd at most 127 characters, every line
under 1024 characters after expansion, no if / && / ||, and only "sunxi_flash read".

Output: 256 KiB (an environment of 0x20000 bytes: CRC32 and the variables; then zeros), for the env_a partition of the card.

  mkenv.py --dtb-at 0x51e6b800 env_a-from-your-tablet.bin env_a-linux.bin
"""
import argparse, re, sys, zlib

ENV_SIZE = 0x20000
PART_SIZE = 0x40000
FDT_DEST = 0xb1e1ce50
FDT_SIZE = 0x30000


def load(path):
    d = open(path, 'rb').read()
    if len(d) < ENV_SIZE:
        sys.exit('%s is shorter than 0x%x bytes' % (path, ENV_SIZE))
    if zlib.crc32(d[4:ENV_SIZE]) != int.from_bytes(d[:4], 'little'):
        sys.exit('the CRC of %s does not match: is it really the env_a partition?' % path)
    kv, order = {}, []
    for x in d[4:ENV_SIZE].split(b'\0'):
        if not x:
            continue
        k, v = x.decode().split('=', 1)
        kv[k] = v
        order.append(k)
    return kv, order


def expand(s, kv, depth=0):
    if depth > 5:
        return s
    return re.sub(r'\$\{(\w+)\}', lambda m: expand(kv.get(m.group(1), ''), kv, depth + 1), s)


def check(kv):
    errs = []
    if len(kv.get('bootcmd', '')) > 127:
        errs.append('bootcmd is longer than 127 characters')
    seen, todo = set(), ['bootcmd']
    while todo:
        k = todo.pop()
        if k in seen or k not in kv:
            continue
        seen.add(k)
        v = kv[k]
        for tok in v.split(';'):
            if len(expand(tok, kv)) >= 1024:
                errs.append('%s: a command is 1024 characters or more after expansion' % k)
        if re.search(r'(^|;)\s*if\s|&&|\|\|', v):
            errs.append('%s uses if / && / ||, which the stock parser does not support' % k)
        for t in v.split(';'):
            w = t.split()
            if w and w[0] == 'sunxi_flash' and (len(w) < 2 or w[1] != 'read'):
                errs.append('%s: only "sunxi_flash read" is allowed: %r' % (k, t.strip()))
        for m in re.finditer(r'\brun\s+([\w\s]+)', v):
            todo.extend(m.group(1).split())
    return errs


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--dtb-at', required=True, type=lambda s: int(s, 0),
                   help='address of the DTB in the loaded boot image, as printed by bootimg.py')
    p.add_argument('src', help='env_a dumped from your tablet')
    p.add_argument('dst', help='output file for the env_a partition of the microSD card')
    a = p.parse_args()
    if a.dtb_at % 8 or not 0x50000000 < a.dtb_at < 0x60000000:
        sys.exit('unexpected --dtb-at 0x%x' % a.dtb_at)
    kv, order = load(a.src)
    kv['bootcmd'] = 'run t10s_boot'
    kv['t10s_boot'] = 'run t10s_try; efex'
    kv['t10s_try'] = ('sunxi_flash read 50000000 boot_b; fdt move %x %x %x; bootm 50000000'
                      % (a.dtb_at, FDT_DEST, FDT_SIZE))
    errs = check(kv)
    if errs:
        sys.exit('check failed:\n  ' + '\n  '.join(errs))
    keys = order + [k for k in kv if k not in order]
    body = b''.join(('%s=%s' % (k, kv[k])).encode() + b'\0' for k in keys) + b'\0'
    if len(body) > ENV_SIZE - 4:
        sys.exit('the environment is too large')
    body += b'\0' * (ENV_SIZE - 4 - len(body))
    out = zlib.crc32(body).to_bytes(4, 'little') + body
    open(a.dst, 'wb').write(out + b'\0' * (PART_SIZE - len(out)))
    print('wrote %s: t10s_try=%s' % (a.dst, kv['t10s_try']))


if __name__ == '__main__':
    main()
