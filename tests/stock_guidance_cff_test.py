"""Synthetic malformed-archive checks; proprietary assets are not test fixtures."""

import hashlib
from pathlib import Path
import struct
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.extract_p5092_guidance_resources import (
    export_resources, png_dimensions, read_cff, safe_name,
)


def fixture(name="A.png"):
    def chunk(kind, payload):
        return (struct.pack(">I", len(payload)) + kind + payload +
                struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF))
    png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 1, 1, 8, 6, 0, 0, 0)) +
           chunk(b"IDAT", zlib.compress(b"\0\xff\0\0\xff")) + chunk(b"IEND", b""))
    name_bytes = name.encode("ascii")
    payload_offset = 56 + 20 + len(name_bytes)
    # Literal single-bucket/single-member layout independent of reader constants.
    header = struct.pack("<IHH6I", 0xBEAF, 24, 2, 255, len(png), len(png), 1, 1, 1)
    bucket = bytes.fromhex("09 00 00 01")  # one hash record at byte 36
    index = hashlib.md5(name.lower().encode("ascii")).digest() + struct.pack("<I", 56)
    member = struct.pack("<5I", len(name_bytes), 0x800000, 0, len(png), payload_offset)
    return bytearray(header + bucket + index + member + name_bytes + png)


class GuidanceCffTest(unittest.TestCase):
    def test_named_member_and_exact_content_digest(self):
        data = fixture("Arrows\\A.png")
        member, = read_cff(data)
        self.assertEqual(member["name"], "Arrows\\A.png")
        self.assertEqual((member["width"], member["height"]), (1, 1))
        self.assertEqual(member["sha256"], hashlib.sha256(data[member["offset"]:]).hexdigest())

    def test_bad_profile_encoding_hash_and_bucket_are_rejected(self):
        for offset, replacement in (
                (6, b"\x04"), (60, b"\0\0\0\0"),
                (36, b"\0" * 16), (32, b"\x09\0\0\x02")):
            with self.subTest(offset=offset):
                data = fixture()
                data[offset:offset + len(replacement)] = replacement
                with self.assertRaises(ValueError):
                    read_cff(data)

    def test_truncated_directory_payload_and_crc_are_rejected(self):
        data = fixture()
        for broken in (data[:20], data[:70], data[:-1], data + b"x"):
            with self.assertRaises(ValueError):
                read_cff(broken)
        data[-1] ^= 1
        with self.assertRaisesRegex(ValueError, "CRC"):
            read_cff(data)

    def test_v3_member_has_two_equal_length_fields(self):
        original = fixture()
        # Independently construct the v3 six-word record from the v2 literal.
        size = len(original) - 81
        data = bytearray(original[:56] + struct.pack("<6I", 5, 0x800000, 0, size, size, 85) + original[76:])
        struct.pack_into("<H", data, 6, 3)
        member, = read_cff(data)
        self.assertEqual((member["name"], member["offset"], member["width"]), ("A.png", 85, 1))
        struct.pack_into("<I", data, 72, size - 1)
        with self.assertRaisesRegex(ValueError, "Unequal"):
            read_cff(data)

    def test_path_traversal_and_absolute_names_are_rejected(self):
        for name in ("..\\x.png", "/x.png", "C:\\x.png", "a/../x.png", "a//b.png", "a\0.png"):
            with self.subTest(name=name), self.assertRaises(ValueError):
                safe_name(name)

    def test_active_xml_reference_resolves_case_and_preserves_exact_bytes(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            source = root / "navigation/resources/app/au/eu/guidanceview"
            source.mkdir(parents=True)
            data = fixture()
            (source / "guidanceviewcommon_328x181.cff").write_bytes(data)
            (source / "guidanceview_default_328x181.xml").write_text('''<config>
                <bitmaparchive filename="guidanceviewcommon_328x181.cff"/>
                <maneuver fg_bitmap="a.PNG" bg_bitmap=""/>
                <!-- <bitmap name="missing.png"/> -->
                </config>''')
            exitview = source.parent / "exitview"
            exitview.mkdir()
            (exitview / "dash.png").write_bytes(data[81:])
            (exitview / "test.evx").write_text('''<config>
                <texture name="RoadTexture" value=""/>
                <texture name="BetweenMarkingTexture" value="dash.png"/>
                <!-- <texture name="ExampleTexture" value="missing.png"/> -->
                </config>''')
            report = export_resources(root / "navigation", root / "output")
            self.assertEqual(report["unresolved"], [])
            self.assertEqual(len(report["xml_references"]), 1)
            self.assertEqual(report["xml_references"][0]["resolved"], "A.png")
            result = (root / "output/guidanceviewcommon_328x181/A.png").read_bytes()
            self.assertEqual(result, data[81:])
            self.assertEqual(png_dimensions(result), (1, 1))
            self.assertEqual(report["texture_references"][0]["resolved"], None)
            self.assertEqual(report["texture_references"][1]["resolved"], True)
            self.assertEqual(len(report["texture_references"]), 2)
            self.assertEqual((root / "output/exitview/dash.png").read_bytes(), result)
            with self.assertRaises(FileExistsError):
                export_resources(root / "navigation", root / "output")


if __name__ == "__main__":
    unittest.main()
