#!/usr/bin/env python3
"""Check that research profiles distinguish active settings from examples."""

from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.inspect_p5092_stock_rgi import geometry_profile, native_style_evidence


PROFILE = b"""<ExitViewConfig>
  <size name="ArrowLineWidth" value="12" />
  <size name="ArrowHeadWidth" value="24" />
  <size name="ArrowHeadLength" value="42" />
  <size name="ArrowHeight" value="4" />
  <size name="ArrowBevelRadius" value="1" />
  <position name="CameraPosition" x="0" y="-4" z="3" />
  <position name="CameraTarget" x="0" y="0" z="0" />
  <!-- <size name="ArrowLineWidth" value="999" /> -->
</ExitViewConfig>"""


class StockStyleTest(unittest.TestCase):
    def test_active_values_ratios_and_z_up_ray(self):
        result = geometry_profile(PROFILE, "synthetic.kdx")
        self.assertEqual(result["settings"]["ArrowLineWidth"]["value"], "12")
        ratios = result["arrow_proportions"]
        self.assertEqual(ratios["ArrowHeadWidth_over_shaft"], 2)
        self.assertEqual(ratios["ArrowHeadLength_over_shaft"], 3.5)
        self.assertAlmostEqual(ratios["ArrowHeight_over_shaft"], 1 / 3)
        self.assertAlmostEqual(ratios["ArrowBevelRadius_over_shaft"], 1 / 12)
        self.assertEqual(result["camera_distance_to_target"], 5)
        self.assertAlmostEqual(result["camera_down_angle_degrees"], 36.8698976458)

    def test_absent_offset_does_not_become_a_zero_default(self):
        result = geometry_profile(PROFILE, "synthetic.evx")
        self.assertNotIn("ArrowZOffset", result["settings"])
        self.assertNotIn("ArrowZOffset_over_shaft", result["arrow_proportions"])

    def test_duplicate_active_settings_are_rejected(self):
        data = PROFILE.replace(b"</ExitViewConfig>",
                               b'<size name="ArrowLineWidth" value="20" /></ExitViewConfig>')
        with self.assertRaisesRegex(ValueError, "Duplicate active"):
            geometry_profile(data, "synthetic.kdx")

    def test_zero_shaft_is_rejected(self):
        with self.assertRaisesRegex(ValueError, "positive"):
            geometry_profile(PROFILE.replace(b'value="12"', b'value="0"'), "synthetic.kdx")

    def test_unknown_native_image_is_rejected_before_offsets_are_read(self):
        with self.assertRaisesRegex(ValueError, "SHA-256"):
            native_style_evidence(b"not the reviewed native image")


if __name__ == "__main__":
    unittest.main()
