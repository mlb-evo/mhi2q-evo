"""XML composition tests with synthetic artwork, without firmware fixtures."""

import hashlib
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.maneuver.preview_stock_guidance import FIXTURES, fixture_plan


class StockGuidanceLayoutTest(unittest.TestCase):
    def setup_plan(self, root, component_x=59, component_y=27):
        resource = root / "guidanceviewcommon_test/A.png"
        resource.parent.mkdir()
        resource.write_bytes(b"synthetic image payload; layout test does not decode")
        digest = hashlib.sha256(resource.read_bytes()).hexdigest()
        manifest = {"archives": {"guidanceviewcommon_test.cff": {"members": [
            {"name": "A.png", "sha256": digest, "width": 210, "height": 153}]}}}
        maneuvers = "".join(f'<maneuver type="{kind}" fg_bitmap="a.PNG" bg_bitmap=""/>' for _, kind in FIXTURES)
        bars = '<bitmap name="A.png"/>' * 17
        xml = root / "default.xml"
        xml.write_text(f'''<config>
          <bitmaparchive filename="guidanceviewcommon_test.cff"/>
          <drawingorderconfiguration drawingmode="0x10">
            <drawingorder name="bitmapstacker"/><drawingorder name="bargraph"/>
          </drawingorderconfiguration>
          <drawingorderconfiguration drawingmode="0x20"><drawingorder name="bitmapstacker"/></drawingorderconfiguration>
          <component name="guidancebox"><position x="0" y="0" width="328" height="181"/></component>
          <component name="bitmapstacker"><position x="{component_x}" y="{component_y}" width="210" height="153"/>
            <drawingconfiguration name="bitmap_maincomponent"><position x="105" y="76" centered="true"/>
              {maneuvers}
              <!-- <maneuver type="IT_DESTINATION_REACHED" fg_bitmap="missing.png"/> -->
            </drawingconfiguration>
          </component>
          <component name="bargraph"><position x="247" y="30" width="22" height="123"/>{bars}</component>
        </config>''')
        return xml, manifest

    def test_native_pixels_centering_component_clip_and_xml_order(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            xml, manifest = self.setup_plan(root)
            scenes = fixture_plan(xml, root, manifest)
            self.assertEqual(len(scenes), 7)
            for scene in scenes:
                first = scene["layers"][0]
                self.assertEqual((first["x"], first["y"]), (59, 27))
                self.assertEqual(first["clip"], [59, 27, 210, 153])
                self.assertEqual((first["width"], first["height"]), (210, 153))
                self.assertEqual(scene["canvas"], [328, 181])
            self.assertEqual(scenes[-1]["bargraph_index"], 8)
            self.assertEqual(scenes[-1]["layers"][1]["clip"], [247, 30, 22, 123])

    def test_placement_follows_xml_instead_of_preview_constants(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            xml, manifest = self.setup_plan(root, 0, 0)
            first = fixture_plan(xml, root, manifest)[0]["layers"][0]
            self.assertEqual((first["x"], first["y"]), (0, 0))

    def test_changed_export_is_rejected(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            xml, manifest = self.setup_plan(root)
            (root / "guidanceviewcommon_test/A.png").write_bytes(b"changed")
            with self.assertRaisesRegex(ValueError, "differs"):
                fixture_plan(xml, root, manifest)


if __name__ == "__main__":
    unittest.main()
