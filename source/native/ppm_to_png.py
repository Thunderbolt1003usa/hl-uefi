"""Convert a QEMU P6 screendump to PNG without extra Python packages."""

import struct
import sys
import zlib
from pathlib import Path


def make_chunk(kind, data):
    return (struct.pack(">I", len(data)) + kind + data
            + struct.pack(">I", zlib.crc32(kind + data)))


source, destination = map(Path, sys.argv[1:])
signature, dimensions, depth, pixels = source.read_bytes().split(b"\n", 3)
width, height = map(int, dimensions.split())
assert signature == b"P6" and depth == b"255" and len(pixels) == width * height * 3
width_bytes = width * 3
rows = b"".join(b"\0" + pixels[i:i + width_bytes] for i in range(0, len(pixels), width_bytes))
header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
destination.write_bytes(b"\x89PNG\r\n\x1a\n" + make_chunk(b"IHDR", header)
                        + make_chunk(b"IDAT", zlib.compress(rows, 9)) + make_chunk(b"IEND", b""))
