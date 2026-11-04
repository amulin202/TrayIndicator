"""Validate either architecture and declare the supported Windows/GUI versions."""
import argparse
from pathlib import Path
import struct

ap = argparse.ArgumentParser()
ap.add_argument('executable', type=Path)
args = ap.parse_args()
image = bytearray(args.executable.read_bytes())
assert image[:2] == b'MZ'
pe = struct.unpack_from('<I', image, 0x3c)[0]
assert image[pe:pe + 4] == b'PE\0\0'
optional = pe + 24
magic=struct.unpack_from('<H', image, optional)[0]
assert magic in (0x10b,0x20b)
struct.pack_into('<HH', image, optional + 40, 10, 0)
struct.pack_into('<HH', image, optional + 48, 6, 0)
args.executable.write_bytes(image)
print('PE verified: '+('x64' if magic==0x20b else 'x86')+'; Windows 10 / GUI subsystem 6.0.')
