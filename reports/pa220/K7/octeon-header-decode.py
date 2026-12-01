#!/usr/bin/env python3
"""Decode / verify a Cavium Octeon bootloader image header (bootloader_header_t)
against the PA-220 Stage2 scan semantics, reverse-engineered from the OEM SPI
backup (see reports/pa220/K7/IMPLEMENTATION.md, 会话 B 修正 3 forensic revision).

Stage2 (link addr = flash offset + 0xbfff0000) gate chain per candidate
header found at a 4KiB-aligned offset (scan range 0x1000..0x600000):

  1. magic @+0x08 == "BOOT" (0x424f4f54)          else advance SILENTLY
  2. hcrc  @+0x0c == crc32(b[0:0xc] ++ b[0x10:hlen])   else advance SILENTLY
  3. board_type BE16 @+0x16 == current board (PA-220: 20021) else SILENTLY
  4. dlen + hlen - 0xc0 >= 0                      else "Invalid length calculated"
  5. spi read dlen+hlen-0xc0 bytes -> buf+0xc0    else "Could not read %d bytes"
  6. crc32(0, buf+hlen, dlen) == dcrc @+0x1c      else "Found corrupted image..."
     equal -> "Found valid ... at offset: 0x%x, size: %d bytes" (size=dlen+hlen),
     candidate remembered, scan CONTINUES; last remembered candidate is booted.

No image size ceiling exists in Stage2 (only the 6 MiB scan window; data read
and boot load have no length cap).

Usage: python3 octeon-header-decode.py IMAGE [IMAGE ...]
Exit 0 if every image passes gates 1/2/4/6, 1 otherwise (gate 3 needs the
device's current board id; PA-220 = 20021, checked against it here).
"""
import struct
import sys
import zlib

MAGIC = 0x424F4F54  # "BOOT"
PA220_BOARD = 20021


def be16(b, o):
    return struct.unpack('>H', b[o:o + 2])[0]


def be32(b, o):
    return struct.unpack('>I', b[o:o + 4])[0]


def be64(b, o):
    return struct.unpack('>Q', b[o:o + 8])[0]


def check(path):
    ok = True
    with open(path, 'rb') as f:
        b = f.read()
    print(f"== {path}  filesize=0x{len(b):x} ({len(b)})")
    if len(b) < 0xc0:
        print("  FAIL: smaller than a 0xc0 header")
        return False
    magic = be32(b, 8)
    hcrc_stored = be32(b, 0xC)
    hlen = be16(b, 0x10)
    rev = be16(b, 0x12)
    board = be16(b, 0x16)
    dlen = be32(b, 0x18)
    dcrc_stored = be32(b, 0x1C)
    addr = be64(b, 0x20)
    itype = be16(b, 0x2C)
    flags = be16(b, 0x2E)
    hcrc_calc = zlib.crc32(b[0:12])
    hcrc_calc = zlib.crc32(b[16:hlen], hcrc_calc) & 0xFFFFFFFF
    if hlen + dlen <= len(b):
        dcrc_calc = zlib.crc32(b[hlen:hlen + dlen]) & 0xFFFFFFFF
    else:
        dcrc_calc = None
    print(f"  magic  {magic:#010x} {'BOOT' if magic == MAGIC else 'BAD'}"
          f"   hcrc   {hcrc_stored:#010x} / {hcrc_calc:#010x} "
          f"{'OK' if hcrc_stored == hcrc_calc else 'MISMATCH'}")
    print(f"  hlen   {hlen:#06x}  rev {rev:#x}  board_type {board}"
          f"  image_type {itype}  flags {flags:#06x}"
          f" (failsafe {'set' if flags & 1 else 'clear'})")
    dc = '?' if dcrc_calc is None else f"{dcrc_calc:#010x}"
    print(f"  dlen   {dlen:#x} ({dlen})   dcrc   {dcrc_stored:#010x} / {dc} "
          f"{'OK' if dcrc_calc == dcrc_stored else 'MISMATCH'}")
    print(f"  addr   {addr:#018x}")
    print(f"  dlen+hlen={dlen + hlen:#x} vs filesize {len(b):#x} -> "
          f"{'exact' if hlen + dlen == len(b) else 'DIFFERS'}")
    gates = [
        ('magic', magic == MAGIC),
        ('hcrc', hcrc_stored == hcrc_calc),
        ('board==20021', board == PA220_BOARD),
        ('len>=0', dlen + hlen - 0xC0 >= 0),
        ('dcrc', dcrc_calc == dcrc_stored),
    ]
    print("  stage2 gates: " +
          '  '.join(f"{n}={'PASS' if v else 'FAIL'}" for n, v in gates))
    if not all(v for n, v in gates):
        ok = False
    return ok


def main(argv):
    if not argv:
        print(__doc__)
        return 2
    rc = 0
    for p in argv:
        if not check(p):
            rc = 1
    return rc


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
