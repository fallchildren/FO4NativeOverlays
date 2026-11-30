#!/usr/bin/env python3
"""Portable shared-map regressions: stdlib only, no game, SDK or image modules."""
import hashlib
import json
import struct
import unittest
from support import ROOT

SOURCES = ROOT / 'third_party/toadstorm-rainyglass'


class RainMapTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.provenance = json.loads((SOURCES / 'provenance.json').read_text())
        cls.expected = json.loads((ROOT / 'config/release-inputs.json').read_text())['rainMaps']

    def test_layout_sources_and_approved_pixels(self):
        for name in ('droplets', 'rivulets'):
            with self.subTest(map=name):
                png = (SOURCES / 'textures' / (name + '.png')).read_bytes()
                self.assertEqual(hashlib.sha256(png).hexdigest(),
                                 self.provenance['textures'][name]['pngSha256'])
                self.assertEqual(png[:8], b'\x89PNG\r\n\x1a\n')
                self.assertEqual(struct.unpack_from('>IIBB', png, 16), (2048, 2048, 8, 6))
                filename = 'toadstorm-' + name + '.dds'
                data = (ROOT / 'Data/NativeOverlays/glass-fx' / filename).read_bytes()
                self.assertEqual(len(data), 22369748)
                self.assertEqual(hashlib.sha256(data).hexdigest(), self.expected[filename])
                self.assertEqual(struct.unpack_from('<4s7I', data),
                                 (b'DDS ', 124, 0x2100f, 2048, 2048, 8192, 0, 12))
                self.assertEqual(struct.unpack_from('<8I', data, 76),
                                 (32, 0x41, 0, 32, 0xff, 0xff00, 0xff0000, 0xff000000))
                self.assertEqual(struct.unpack_from('<5I', data, 108), (0x401008, 0, 0, 0, 0))
                self.assertEqual(hashlib.sha256(data[128:128+2048*2048*4]).hexdigest(),
                                 self.provenance['runtimeDDS']['sourcePixelsSha256'][name])

    def test_every_mip_averages_source_channels_independently(self):
        for name in ('droplets', 'rivulets'):
            data = (ROOT / 'Data/NativeOverlays/glass-fx' / ('toadstorm-' + name + '.dds')).read_bytes()
            source = memoryview(data)[128:128+2048*2048*4]
            offset, size = 128, 2048
            for level in range(12):
                # Independent integer reference: one complete source footprint
                # per mip, all four packed channels. Never use alpha as weight.
                scale = 2048 // size
                x = y = size // 2
                x0, y0 = x * scale, y * scale
                for channel in range(4):
                    total = sum(sum(source[(row*2048+x0)*4+channel:
                                          (row*2048+x0+scale)*4:4])
                                for row in range(y0, y0+scale))
                    expected = round(total / (scale*scale))
                    actual = data[offset+(y*size+x)*4+channel]
                    with self.subTest(map=name, mip=level, channel=channel):
                        self.assertEqual(actual, expected)
                offset += size*size*4
                size = max(1, size//2)
            self.assertEqual(offset, len(data), 'no missing or trailing mip bytes')


if __name__ == '__main__':
    unittest.main()
