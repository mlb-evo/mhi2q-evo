#!/usr/bin/env python3
"""Compare the pinned original XML palette with the saved native color binding."""
import json
from pathlib import Path
import sys
import xml.etree.ElementTree as ET
ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.firmware.embed_stock_renderer_resources import payloads
from tools.firmware.emulate_p5092_kdk_material import native_uniforms
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256
from tools.firmware.inspect_p5092_wireless_path import SavedELF


def main():
    navigation = ROOT / 'local_logs/stock-rgi-20261108/files/navigation'
    xml = next(data for name, _, data in payloads(navigation) if name == 'kdk.xml')
    tree = ET.fromstring(xml)
    colors = [int(tree.find("./color[@name='%s']" % name).attrib['value'], 16)
              for name in ('RecommendedArrowColor', 'RecommendedArrowFillColor')]
    assert colors[0] == colors[1] == 0x528ade
    assert tree.find("./bool[@name='UseRouteColorFromMapConfig']").attrib['value'] == '0'
    elf = SavedELF(navigation / 'libPathfinderApp.so', PATHFINDER_SHA256)
    actual = native_uniforms(elf)['u_color']
    expected = [82 / 255, 138 / 255, 222 / 255, 1]
    assert all(abs(a - b) < 1e-6 for a, b in zip(actual, expected))
    output = ROOT / 'build/stock-arrow-color'
    output.mkdir(parents=True, exist_ok=True)
    (output / 'verification.json').write_text(json.dumps({
        'pathfinder_sha256': elf.sha256, 'xml_colors': colors, 'native_u_color': actual,
        'scope': 'Native mesh BGR to u_color binding; callbacks are receivers, no GPU or global blink proof'
    }, indent=2) + '\n')
    print('Original XML palette and saved ARM u_color match:', actual)


if __name__ == '__main__':
    main()
