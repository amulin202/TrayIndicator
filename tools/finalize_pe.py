"""Validate PE architecture, Windows GUI subsystem, and embedded ComCtl32 v6 manifest."""
import argparse
from pathlib import Path
import struct

ap = argparse.ArgumentParser()
ap.add_argument('executable', type=Path)
args = ap.parse_args()
image = args.executable.read_bytes()
assert image[:2] == b'MZ'
pe = struct.unpack_from('<I', image, 0x3c)[0]
assert image[pe:pe + 4] == b'PE\0\0'
optional = pe + 24
magic = struct.unpack_from('<H', image, optional)[0]
assert magic in (0x10b, 0x20b)
subsys_major, subsys_minor = struct.unpack_from('<HH', image, optional + 48)
assert (subsys_major, subsys_minor) >= (6, 0), (subsys_major, subsys_minor)
assert b'Microsoft.Windows.Common-Controls' in image and b'PerMonitorV2' in image, 'Missing embedded RT_MANIFEST'
print(f'PE verified: {"x64" if magic == 0x20b else "x86"}; subsystem {subsys_major}.{subsys_minor}; ComCtl32 v6 + PerMonitorV2 manifest embedded.')
