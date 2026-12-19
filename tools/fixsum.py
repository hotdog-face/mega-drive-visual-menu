#!/usr/bin/env python3
"""Pad a Genesis ROM to an even size, set its ROM-end header field and checksum."""
import struct
import sys

p = sys.argv[1]
d = bytearray(open(p, "rb").read())
if len(d) % 2:
    d.append(0)
struct.pack_into(">I", d, 0x1A4, len(d) - 1)
s = sum(struct.unpack(">%dH" % ((len(d) - 0x200) // 2), d[0x200:])) & 0xFFFF
struct.pack_into(">H", d, 0x18E, s)
open(p, "wb").write(d)
