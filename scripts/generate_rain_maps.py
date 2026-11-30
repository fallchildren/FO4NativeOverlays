#!/usr/bin/env python3
"""Reproduce the shared packed-data DDS maps; never writes to a game install.

Authoring only: requires NumPy and Pillow, not needed for a normal source build.
Run with --check to compare without writing any files.
"""
import argparse
import hashlib
import json
import struct
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
SOURCES = ROOT / 'third_party/toadstorm-rainyglass'
OUTPUT = ROOT / 'Data/NativeOverlays/glass-fx'


def encode_dds(pixels):
    height, width, channels = pixels.shape
    if pixels.dtype != np.uint8 or channels != 4 or width != height or width < 1 or width & (width - 1):
        raise ValueError('Expected square power-of-two RGBA8 source pixels')
    mips = width.bit_length()
    header = bytearray(128)
    struct.pack_into('<4s7I', header, 0, b'DDS ', 124, 0x2100f,
                     height, width, width * 4, 0, mips)
    struct.pack_into('<8I', header, 76, 32, 0x41, 0, 32,
                     0xff, 0xff00, 0xff0000, 0xff000000)
    struct.pack_into('<I', header, 108, 0x401008)
    levels = []
    work = pixels.astype(np.float32)
    while True:
        levels.append(np.rint(work).clip(0, 255).astype(np.uint8).tobytes())
        height, width, _ = work.shape
        if width == height == 1:
            break
        # All four channels carry independent DATA. Do not premultiply alpha,
        # apply sRGB filtering, sharpen, or renormalize the packed values.
        # Retain the unquantized float working chain between levels.
        work = work.reshape(height // 2, 2, width // 2, 2, 4).mean(axis=(1, 3))
    return bytes(header) + b''.join(levels)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true', help='verify only; do not write')
    args = parser.parse_args()
    provenance = json.loads((SOURCES / 'provenance.json').read_text())
    expected = json.loads((ROOT / 'config/release-inputs.json').read_text())['rainMaps']
    for name in ('droplets', 'rivulets'):
        source = SOURCES / 'textures' / (name + '.png')
        if hashlib.sha256(source.read_bytes()).hexdigest() != provenance['textures'][name]['pngSha256']:
            raise ValueError('Unreviewed source PNG: ' + name)
        with Image.open(source) as image:
            if image.mode != 'RGBA' or image.size != (2048, 2048):
                raise ValueError('Unexpected source PNG layout: ' + name)
            pixels = np.array(image)
        raw = encode_dds(pixels)
        filename = 'toadstorm-' + name + '.dds'
        if hashlib.sha256(raw).hexdigest() != expected[filename]:
            raise ValueError('Generated map differs from the reviewed mip chain: ' + name)
        target = OUTPUT / filename
        if args.check:
            if target.read_bytes() != raw:
                raise ValueError('Shared DDS needs regeneration: ' + name)
        else:
            target.write_bytes(raw)
        print(('Verified ' if args.check else 'Generated ') + filename + f': {len(raw)} bytes')


if __name__ == '__main__':
    main()
