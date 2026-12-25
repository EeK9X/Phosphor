#!/usr/bin/env python3
"""Checks 64-bit Windows files for relocations that break thread-local storage once Windows moves the file in memory.
Seen with Rust 1.101.0 and MinGW ld 2.41.90. 32-bit files can't be told apart this way: build them with 1.100.1.
usage: check-tls-relocs.py file.exe file.dll ...   exit 1 when one is broken"""
import struct, sys
bad = False
for f in sys.argv[1:]:
    b = open(f, 'rb').read()
    pe = struct.unpack_from('<I', b, 0x3c)[0]
    count, opt_size = struct.unpack_from('<H', b, pe + 6)[0], struct.unpack_from('<H', b, pe + 20)[0]
    opt = pe + 24
    if struct.unpack_from('<H', b, opt)[0] != 0x20b:
        print(f'{f}: 32-bit, not checked'); continue
    rva, size = struct.unpack_from('<II', b, opt + 112 + 5 * 8)
    secs = [struct.unpack_from('<8sIIII', b, opt + opt_size + 40 * i) for i in range(count)]
    p = next((rva - v + r for _, vs, v, rs, r in secs if v <= rva < v + max(vs, rs)), None) if size else None
    n, end = 0, (p or 0) + size
    while p is not None and p < end:
        page, block = struct.unpack_from('<II', b, p)
        if block < 8: break
        n += sum(struct.unpack_from('<H', b, p + 8 + 2 * i)[0] >> 12 == 3 for i in range((block - 8) // 2))
        p += block
    print(f'{f}: ' + (f'BROKEN, {n} 32-bit relocations in 64-bit code' if n else 'OK'))
    bad |= n > 0
sys.exit(bad)
