#!/usr/bin/env python3
"""tools/elf2hex.py ELF -- an ELF file's program-memory segments as Intel HEX on
stdout: each PT_LOAD at its physical (load) address, skipping AVR's data space
(0x800000 and up). For fw/build.sh, where there's no objcopy for AVR."""
import struct
import sys


def segments(img):
    if img[:4] != b"\x7fELF" or img[4] != 1:
        sys.exit("elf2hex: not a 32-bit ELF file")
    e = ">" if img[5] == 2 else "<"
    phoff, = struct.unpack_from(e + "I", img, 28)
    phentsize, phnum = struct.unpack_from(e + "HH", img, 42)
    for i in range(phnum):
        p_type, off, _vaddr, paddr, filesz = struct.unpack_from(e + "IIIII", img, phoff + i * phentsize)
        if p_type == 1 and filesz and paddr < 0x800000:
            yield paddr, img[off:off + filesz]


def record(addr, rtype, data):
    body = bytes([len(data), (addr >> 8) & 0xFF, addr & 0xFF, rtype]) + data
    return ":" + body.hex().upper() + "%02X" % ((-sum(body)) & 0xFF)


def main():
    img = open(sys.argv[1], "rb").read()
    upper = 0
    for base, data in sorted(segments(img)):
        for i in range(0, len(data), 16):
            addr = base + i
            if addr >> 16 != upper:
                upper = addr >> 16
                print(record(0, 4, struct.pack(">H", upper)))
            print(record(addr & 0xFFFF, 0, data[i:i + 16]))
    print(record(0, 1, b""))


main()
