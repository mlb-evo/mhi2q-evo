"""Regression for native KDX color destinations, without firmware or Unicorn."""
from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.emulate_p5092_kdk_road import configure, CONFIG


class Memory:
    def __init__(self):
        self.u = self
        self.bytes = {}

    def mem_write(self, address, data):
        self.bytes.update((address + index, value) for index, value in enumerate(data))

    def words(self, address, *values):
        self.mem_write(address, struct.pack('<' + 'I' * len(values), *values))

    def floats(self, address, *values):
        self.mem_write(address, struct.pack('<' + 'f' * len(values), *values))

    def read(self, address, count):
        return bytes(self.bytes[address + index] for index in range(count))


def profile(road_color='0x505050'):
    return {'settings': {key: {'value': value} for key, value in {
        'LaneWidth': '18 16 14 12 11 5 4.5',
        'BorderMarkingWidth': '4 3.6 3.2 3.1 3 1.6 1.5',
        'RoadColor': ' '.join([road_color] * 7),
        'RoadColorFaded': ' '.join(['0x222d31'] * 7),
        'BorderMarkingColor': ' '.join(['0x787878'] * 7),
        'BorderMarkingColorFaded': ' '.join(['0x293539'] * 7),
    }.items()}}


class KdkRoadConfigTest(unittest.TestCase):
    def test_normal_faded_and_border_have_distinct_native_destinations(self):
        memory = Memory()
        configure(memory, profile(), 4, 1, False, 3)
        # Literal destinations from ARM KDX-parser table at eb812c..eb816c;
        # 1aa is RoadColorFaded, not BorderMarkingColor.
        for offset, expected in ((0x177, b'\x50\x50\x50'),
                                 (0x1AA, b'\x31\x2d\x22'),
                                 (0x1DD, b'\x78\x78\x78'),
                                 (0x210, b'\x39\x35\x29')):
            self.assertEqual(memory.read(CONFIG + offset, 21), expected * 7)

    def test_non_grey_colors_preserve_native_byte_order(self):
        memory = Memory()
        configure(memory, profile('0x123456'), 0, 1, False, 1)
        self.assertEqual(memory.read(CONFIG + 0x177, 21), bytes.fromhex('56 34 12') * 7)


if __name__ == '__main__':
    unittest.main()
