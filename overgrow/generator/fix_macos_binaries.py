#!/usr/bin/env python3
"""
Repairs compiled Python modules that recent macOS refuses to load with:

    section '__DATA/__thread_bss' has a zero-fill section type, but offset field is not zero

Some older toolchains (SciPy's Fortran modules for Python 3.10 among them) write a file
offset into zero-fill sections. Zero-fill sections have no bytes in the file, so the
offset is meaningless; newer dyld rejects it. This sets it to 0 and re-signs the file
(ad hoc), only for modules that fail to load with exactly that error.

Usage: fix_macos_binaries.py <site-packages folder>
"""

import ctypes
import os
import struct
import subprocess
import sys
from pathlib import Path

MH_MAGIC_64 = 0xFEEDFACF
LC_SEGMENT_64 = 0x19
ZEROFILL_TYPES = {0x1, 0xC, 0x12}  # S_ZEROFILL, S_GB_ZEROFILL, S_THREAD_LOCAL_ZEROFILL


def broken(path):
    try:
        ctypes.CDLL(str(path), mode=os.RTLD_LAZY)
        return False
    except OSError as e:
        return "zero-fill section type" in str(e)


def patch(path):
    data = bytearray(path.read_bytes())
    magic, _, _, _, ncmds, _, _, _ = struct.unpack_from("<8I", data, 0)
    if magic != MH_MAGIC_64:
        return 0
    fixed = 0
    pos = 32
    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from("<2I", data, pos)
        if cmd == LC_SEGMENT_64:
            nsects = struct.unpack_from("<I", data, pos + 64)[0]
            sect = pos + 72
            for _ in range(nsects):
                offset = struct.unpack_from("<I", data, sect + 48)[0]
                flags = struct.unpack_from("<I", data, sect + 64)[0]
                if (flags & 0xFF) in ZEROFILL_TYPES and offset != 0:
                    struct.pack_into("<I", data, sect + 48, 0)
                    fixed += 1
                sect += 80
        pos += cmdsize
    if fixed:
        path.write_bytes(bytes(data))
        subprocess.run(["codesign", "--force", "--sign", "-", str(path)], check=True, capture_output=True)
    return fixed


def main():
    if sys.platform != "darwin":
        return 0
    site = Path(sys.argv[1])
    repaired = []
    for so in site.rglob("*.so"):
        if broken(so) and patch(so) and not broken(so):
            repaired.append(so.relative_to(site))
    for name in repaired:
        print("repaired", name)
    return 0


if __name__ == "__main__":
    sys.exit(main())
