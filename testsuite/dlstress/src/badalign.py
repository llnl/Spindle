#!/usr/bin/env python3
"""Copy an ELF64 shared object and set p_align of the first PT_LOAD to a
non-power-of-two so ld.so rejects it with 'ELF load command alignment not
page-aligned'."""
import struct, sys
src, dst = sys.argv[1], sys.argv[2]
data = bytearray(open(src, "rb").read())
e_phoff = struct.unpack_from("<Q", data, 0x20)[0]
e_phentsize, e_phnum = struct.unpack_from("<HH", data, 0x36)
for i in range(e_phnum):
    off = e_phoff + i * e_phentsize
    p_type = struct.unpack_from("<I", data, off)[0]
    if p_type == 1:  # PT_LOAD
        struct.pack_into("<Q", data, off + 0x30, 3)  # p_align = 3
        break
open(dst, "wb").write(data)
