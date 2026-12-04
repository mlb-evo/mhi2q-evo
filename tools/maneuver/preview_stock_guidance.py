#!/usr/bin/env python3
"""Build a local CGL preview of original stock bitmap scenes, using stock XML.

Positional inputs: extracted navigation root, named-resource export, new output
directory. No head-unit access. This does not select scenes from CarPlay data.
"""

import argparse
import hashlib
import json
from pathlib import Path
import platform
import subprocess
import sys
import xml.etree.ElementTree as ET

REPOSITORY = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPOSITORY))
from tools.firmware.extract_p5092_guidance_resources import safe_name


FIXTURES = (
    ("destination", "IT_DESTINATION_REACHED"),
    ("destination-left", "TT_DESTINATION_REACHED_LEFT"),
    ("destination-right", "TT_DESTINATION_REACHED_RIGHT"),
    ("destination-offroad", "TT_OFFROAD_DESTINATION_REACHED"),
    ("uturn-left", "TT_UTURN (left)"),
    ("uturn-right", "TT_UTURN (right)"),
)
PROFILES = ("328x181", "210x153")
DRAWINGMODE_DESTINATION = 0x10
DRAWINGMODE_UTURN = 0x20
PREVIEW_BARGRAPH_INDEX = 8  # Explicit middle frame, not a distance-to-frame rule.


def rectangle(element):
    return [int(element.attrib[k]) for k in ("x", "y", "width", "height")]


def fixture_plan(xml, export, manifest):
    root = ET.fromstring(xml.read_bytes())
    archive_name = root.find("bitmaparchive").attrib["filename"]
    archive = manifest["archives"][archive_name]
    members = {m["name"].lower(): m for m in archive["members"]}
    components = {e.attrib["name"]: e for e in root.findall("component")}
    canvas = rectangle(components["guidancebox"].find("position"))
    if canvas[:2] != [0, 0]:
        raise ValueError("Unsupported nonzero canvas origin")
    clip = rectangle(components["bitmapstacker"].find("position"))
    config = components["bitmapstacker"].find("drawingconfiguration[@name='bitmap_maincomponent']")
    anchor = config.find("position")
    if anchor.get("centered") != "true":
        raise ValueError("Expected centered stock bitmap anchor")
    anchor_x, anchor_y = int(anchor.attrib["x"]), int(anchor.attrib["y"])

    def layer(name, component_clip, centered):
        member = members[name.lower()]
        path = export / Path(archive_name).stem / safe_name(member["name"])
        if hashlib.sha256(path.read_bytes()).hexdigest() != member["sha256"]:
            raise ValueError("Exported resource differs from archive manifest")
        if centered:
            # Integer anchor convention for the odd 153-pixel sprite height.
            x = component_clip[0] + anchor_x - member["width"] // 2
            y = component_clip[1] + anchor_y - member["height"] // 2
        else:
            x, y = component_clip[:2]
        return {"file": str(path), "source_name": member["name"], "sha256": member["sha256"],
                "x": x, "y": y, "clip": component_clip,
                "width": member["width"], "height": member["height"]}

    scenes = []
    for label, maneuver_type in FIXTURES:
        drawing_mode = DRAWINGMODE_UTURN if label.startswith("uturn") else DRAWINGMODE_DESTINATION
        orders = [o for o in root.findall("drawingorderconfiguration")
                  if int(o.attrib["drawingmode"], 0) == drawing_mode]
        if len(orders) != 1:
            raise ValueError("Missing unique stock drawing order")
        order = [e.attrib["name"] for e in orders[0].findall("drawingorder")]
        entries = [e for e in config.findall("maneuver") if e.attrib["type"] == maneuver_type]
        if len(entries) != 1 or "bitmapstacker" not in order:
            raise ValueError("Missing unique stock maneuver bitmap")
        entry = entries[0]
        layers = [layer(entry.attrib[k], clip, True) for k in ("bg_bitmap", "fg_bitmap") if entry.get(k)]
        scenes.append({"name": label, "maneuver": maneuver_type, "canvas": canvas[2:],
                       "xml": str(xml), "xml_sha256": hashlib.sha256(xml.read_bytes()).hexdigest(),
                       "drawing_order": order, "layers": layers})
    destination = next(s for s in scenes if s["name"] == "destination")
    bar = components["bargraph"]
    bar_name = bar.findall("bitmap")[PREVIEW_BARGRAPH_INDEX].attrib["name"]
    if destination["drawing_order"].index("bargraph") < destination["drawing_order"].index("bitmapstacker"):
        raise ValueError("Unexpected bargraph order")
    scenes.append(dict(destination, name="destination-bargraph", bargraph_index=PREVIEW_BARGRAPH_INDEX,
                       layers=destination["layers"] + [layer(bar_name, rectangle(bar.find("position")), False)]))
    return scenes


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("navigation", type=Path)
    parser.add_argument("export", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    if platform.system() != "Darwin":
        parser.error("CGL preview requires macOS")
    export = args.export.resolve(strict=True)
    manifest = json.loads((export / "manifest.json").read_text())
    plans = []
    for profile in PROFILES:
        xml = args.navigation.resolve(strict=True) / "resources/app/au/eu/guidanceview" / f"guidanceview_default_{profile}.xml"
        plans.extend(dict(s, profile=profile) for s in fixture_plan(xml, export, manifest))
    args.output.mkdir(parents=True, exist_ok=False)
    output = args.output.resolve()
    binary = output / "preview"
    subprocess.run([
        "cc", "-std=c99", "-Wall", "-Wextra", "-Werror", "-DPLATFORM_MACOS",
        "-fsanitize=address,undefined", "-g",
        "tools/maneuver/preview_stock_bitmap.c", "src/maneuver_render/stock_bitmap.c",
        "src/common/async_log.c", "-pthread", "-framework", "OpenGL",
        "-framework", "CoreGraphics", "-framework", "ImageIO", "-framework", "CoreFoundation",
        "-o", str(binary),
    ], cwd=REPOSITORY, check=True)
    for scene in plans:
        target = output / f"{scene['name']}-{scene['profile']}.png"
        command = [str(binary), str(target), *map(str, scene["canvas"])]
        for bitmap in scene["layers"]:
            command += [bitmap["file"], str(bitmap["x"]), str(bitmap["y"]), *map(str, bitmap["clip"])]
        subprocess.run(command, check=True)
        scene["output"] = str(target)
    (output / "scenes.json").write_text(json.dumps(plans, indent=2) + "\n")
    print(f"Rendered and CPU-checked {len(plans)} original-resource scenes in {output}")


if __name__ == "__main__":
    main()
