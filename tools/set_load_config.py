#!/usr/bin/env python3
"""Enters a 64-bit program's .loadcfg section (src/common/load_config.cpp) in its header as the load configuration.

  set_load_config.py <exe>          after linking
  set_load_config.py --check <exe>  fails unless Windows will load the program's DLLs from the system folder only
"""
import struct
import sys

SYSTEM32 = 0x800  # LOAD_LIBRARY_SEARCH_SYSTEM32


def main():
    check = sys.argv[1] == "--check"
    path = sys.argv[-1]
    data = bytearray(open(path, "rb").read())
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    count, optional_size = struct.unpack_from("<H12xH", data, pe + 6)
    optional = pe + 24
    if struct.unpack_from("<H", data, optional)[0] != 0x20B:
        sys.exit(f"{path}: not a 64-bit program")
    entry = optional + 112 + 10 * 8  # data directory 10: load configuration
    sections = optional + optional_size
    for i in range(count):
        name, _, rva, _, offset = struct.unpack_from("<8sIIII", data, sections + 40 * i)
        if name.rstrip(b"\0") == b".loadcfg":
            break
    else:
        sys.exit(f"{path}: no .loadcfg section")
    size = struct.unpack_from("<I", data, offset)[0]
    if struct.unpack_from("<H", data, offset + 0x4E)[0] != SYSTEM32:
        sys.exit(f"{path}: the load configuration doesn't name the system folder")
    if check:
        if struct.unpack_from("<II", data, entry) != (rva, size):
            sys.exit(f"{path}: the load configuration isn't in the header")
        return
    struct.pack_into("<II", data, entry, rva, size)
    open(path, "wb").write(data)


main()
