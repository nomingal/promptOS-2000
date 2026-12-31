#!/usr/bin/env python3
"""Create a disposable 256 MiB MBR disk with two FAT32-LBA partition entries.
The partitions are intentionally unformatted: this stage tests block I/O + MBR scan.
"""
import struct
from pathlib import Path

path = Path('promptos-test-disk.img')
sectors = 256 * 1024 * 1024 // 512
mbr = bytearray(512)
entries = [
    # boot flag, type, start LBA, length in sectors
    (0x80, 0x0C, 2048, 128 * 1024 * 1024 // 512),
    (0x00, 0x0C, 2048 + 128 * 1024 * 1024 // 512,
     sectors - (2048 + 128 * 1024 * 1024 // 512)),
]
for i, (boot, typ, start, size) in enumerate(entries):
    off = 446 + i * 16
    mbr[off] = boot
    mbr[off + 4] = typ
    struct.pack_into('<II', mbr, off + 8, start, size)
mbr[510:512] = b'\x55\xAA'
with path.open('wb') as f:
    f.truncate(sectors * 512)
    f.seek(0)
    f.write(mbr)
print(f'Created {path} ({sectors} sectors) with two FAT32 partition entries.')
print('Note: partitions are not formatted yet; this is an MBR/block-driver smoke test.')
