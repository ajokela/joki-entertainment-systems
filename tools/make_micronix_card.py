#!/usr/bin/env python3
"""
Pack a Micronix hard disk image and its two boot ROMs into one .mnx file for the JES-01 (copy it to /ROMS on the microSD card).

  make_micronix_card.py --rom mon500.bin --boot l1boot.bin --disk disk.img --cylinders 306 --heads 4 --sectors 17 \\
                        --title "Micronix 2.0" -o "Micronix 2.0.mnx"

The disk image is the plain blocks of 512 bytes in the order cylinder, head, sector. --skip leaves out bytes in front of them.

Layout (jes_mnx_load() in firmware/chipset/jes_micronix.c reads it):
  0x0000  "JESMNX" 1A 01, cylinders (16 bit), heads, sectors, interrupt line of the disk, switches of the MPZ80 card, 0, 0
  0x0010  title, 31 characters at most, filled up with zeros
  0x0030  where the disk has the time of its last change (32 bit, counted from the start of the disk, 0 = nowhere)
  0x0800  ROM of the MPZ80 card, 2 KB
  0x1000  boot ROM at the top of the memory, 4 KB
  0x2000  the disk
"""
import argparse
import struct

HEADER = 0x2000


def read(path, size):
    with open(path, "rb") as f:
        data = f.read()
    if len(data) > size:
        raise SystemExit(f"{path} is longer than {size} bytes")
    return data.ljust(size, b"\xff")


def main():
    p = argparse.ArgumentParser(description="Pack a Micronix disk and its boot ROMs into a .mnx file")
    p.add_argument("--rom", required=True, help="ROM of the MPZ80 card (mon500.bin)")
    p.add_argument("--boot", required=True, help="boot ROM (l1boot.bin)")
    p.add_argument("--disk", required=True)
    p.add_argument("--skip", type=int, default=0, help="bytes in front of the first block")
    p.add_argument("--cylinders", type=int, required=True)
    p.add_argument("--heads", type=int, required=True)
    p.add_argument("--sectors", type=int, required=True)
    p.add_argument("--irq", type=int, default=1, help="interrupt line of the disk")
    p.add_argument("--switches", type=lambda v: int(v, 0), default=0x14, help="0x14: boot from the hard disk")
    p.add_argument("--root", type=int, default=1, help="first cylinder of the root file system, for the clock (-1: no clock)")
    p.add_argument("--title", default="Micronix")
    p.add_argument("-o", "--output", required=True)
    a = p.parse_args()

    size = a.cylinders * a.heads * a.sectors * 512
    with open(a.disk, "rb") as f:
        f.seek(a.skip)
        disk = f.read(size)
    if len(disk) != size:
        raise SystemExit(f"{a.disk} has {len(disk)} bytes of disk, not {size}")

    header = bytearray(HEADER)
    struct.pack_into("<8sHBBBB", header, 0, b"JESMNX\x1a\x01", a.cylinders, a.heads, a.sectors, a.irq, a.switches)
    if a.root >= 0:  # s_time in block 1, the superblock
        struct.pack_into("<I", header, 0x30, (a.root * a.heads * a.sectors + 1) * 512 + 412)
    header[0x10:0x30] = a.title.encode("ascii")[:31].ljust(32, b"\0")
    header[0x800:0x1000] = read(a.rom, 0x800)
    header[0x1000:0x2000] = read(a.boot, 0x1000)
    with open(a.output, "wb") as f:
        f.write(header + disk)
    print(f"{a.output}: {len(header) + size} bytes, {a.cylinders} x {a.heads} x {a.sectors} blocks")


if __name__ == "__main__":
    main()
