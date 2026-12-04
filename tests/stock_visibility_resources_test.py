"""Original GuidanceView validation and build-time duration extraction."""
from pathlib import Path
import sys
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.embed_stock_renderer_resources import ROOT, payloads, visibility_parameters


class VisibilityResourcesTest(unittest.TestCase):
    def test_complete_original(self):
        raw = next(raw for name, _, raw in payloads(
            ROOT / 'local_logs/stock-rgi-20261108/files/navigation') if name == 'guidanceview.xml')
        self.assertEqual(visibility_parameters(raw), (300, 300))
        # Durations must come from the XML fields, not a hardcoded profile timer.
        changed = raw.replace(b'blendin_time="300"', b'blendin_time="127"')
        self.assertNotEqual(changed, raw)
        self.assertEqual(visibility_parameters(changed), (127, 300))
        for field, value in ((b'blendout_time="300"', b'blendout_time="-1"'),
                             (b'blendin_time="300"', b'blendin_time="4294967296"'),
                             (b'dccolor="0x00000000"', b'dccolor="0x00000001"')):
            with self.assertRaises(ValueError):
                visibility_parameters(raw.replace(field, value))


if __name__ == '__main__':
    unittest.main()
