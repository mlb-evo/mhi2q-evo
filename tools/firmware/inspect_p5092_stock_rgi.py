#!/usr/bin/env python3
"""Inventory locally extracted stock navigation resources; never contact the HU.

Input is the files/navigation directory produced by inspect_audi_connect_image.py.
Output must be a new directory. PNG carving validates chunks, but does not decode
the CFF directory or associate archive names with carved images.
"""

import argparse
import hashlib
import json
import math
from pathlib import Path
import re
import struct
import xml.etree.ElementTree as ET
import zlib


PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
PNG_CHUNK_LENGTH_SIZE = struct.calcsize(">I")
PNG_CHUNK_TYPE_SIZE = struct.calcsize("4s")
PNG_CHUNK_HEADER_SIZE = PNG_CHUNK_LENGTH_SIZE + PNG_CHUNK_TYPE_SIZE
PNG_CHUNK_CRC_SIZE = struct.calcsize(">I")
PNG_CRC_MASK = 0xFFFFFFFF
PNG_IHDR_SIZE = 13
PNG_IEND_SIZE = 0
ANCHORS = (
    "KDKDataLoaded:", "could not load edges", "!!!missing data!!!",
    "CreateConnectionsUsingDatabase:", "KDKRenderer::CreateGeometry",
    "JunctionImage::GenerateJunctionImage", "JunctionImageHelper::GetLaneData",
    "EXTT_JUNCTION_VIEW", "Error reading junction view table",
    "BitmapStackerData", "GUIDANCEVIEW_SIGNPOST", "CreateRenderKDKTarget",
    "CreateRenderExitViewTarget", "CreateRenderDefaultTarget",
)
PATHFINDER_SHA256 = "357663e8a44787aa73ae917e4b48d399265a01601b7700efe55dacf62008d0e8"
STYLE_NATIVE_WORDS = {
    # Config-parser destination addresses: head width/length, body height, bevel.
    0xeb621c: 0xe28720b8, 0xeb6230: 0xe28720bc,
    0xeb6244: 0xe28720c0, 0xeb6294: 0xe28720d0,
    # ArrowGeometry copies these settings after a common scale multiplication.
    0xae9954: 0xed937a01, 0xae9958: 0xedd37a2e, 0xae995c: 0xee677a27,
    0xae9974: 0xed937a01, 0xae9978: 0xedd37a2f, 0xae997c: 0xee677a27,
    0xae9984: 0xed937a01, 0xae9988: 0xedd37a2a, 0xae998c: 0xee677a27,
    0xae9994: 0xed937a01, 0xae9998: 0xedd37a30, 0xae999c: 0xee677a27,
    0xae99a4: 0xed937a01, 0xae99a8: 0xedd37a34, 0xae99ac: 0xee677a27,
    # Camera-key interpolation: (scalar - start) / (end - start).
    0xabb470: 0xedd06a03, 0xabb474: 0xed907a04, 0xabb478: 0xee377a66,
    0xabb488: 0xee777ae6, 0xabb48c: 0xeec78a87,
}


def native_style_evidence(data):
    if hashlib.sha256(data).hexdigest() != PATHFINDER_SHA256:
        raise ValueError("Unsupported Pathfinder SHA-256 for native style checks")
    # These selected code addresses have identical ELF VA/file offsets in this
    # pinned image; do not apply that assumption to its data segment or another ELF.
    for address, expected in STYLE_NATIVE_WORDS.items():
        if struct.unpack_from("<I", data, address)[0] != expected:
            raise ValueError("Changed native style instruction at %#x" % address)
    return {
        "sha256": PATHFINDER_SHA256, "verified_words": len(STYLE_NATIVE_WORDS),
        "arrow_geometry_common_scale": {
            "scale_field": "config + 0x04", "shaft_width": "config + 0xa8",
            "head_width": "config + 0xb8", "head_length": "config + 0xbc",
            "body_height": "config + 0xc0", "bevel_radius": "config + 0xd0",
        },
        "scope": "static word checks; no mesh execution, final camera, FOV axis or interpolation input semantics",
    }


def geometry_profile(data, relative):
    """Read active settings, preserving absent fields instead of adding defaults.

    These are firmware artwork/world-space parameters, not protocol fields or
    instructions to configure the project renderer.
    """
    root = ET.fromstring(data)
    settings = {}
    for element in root:
        name = element.get("name")
        if not name:
            continue
        if name in settings:
            raise ValueError("Duplicate active geometry setting: " + name)
        settings[name] = {"tag": element.tag, **element.attrib}
    shaft = float(settings["ArrowLineWidth"]["value"])
    if shaft <= 0:
        raise ValueError("ArrowLineWidth must be positive")
    proportions = {}
    for field in ("ArrowHeadWidth", "ArrowHeadLength", "ArrowHeight", "ArrowZOffset",
                  "ArrowBevelRadius", "ArrowLineInnerWidth"):
        if field in settings:
            proportions[field + "_over_shaft"] = float(settings[field]["value"]) / shaft
    eye, target = (settings[name] for name in ("CameraPosition", "CameraTarget"))
    delta = [float(eye[axis]) - float(target[axis]) for axis in ("x", "y", "z")]
    horizontal = math.hypot(delta[0], delta[1])
    return {
        "path": relative, "settings": settings, "arrow_proportions": proportions,
        "camera_distance_to_target": math.hypot(*delta),
        "camera_down_angle_degrees": math.degrees(math.atan2(abs(delta[2]), horizontal)),
        "camera_scope": "configured z-up look ray; not the runtime fitted camera or FOV axis",
    }


def carve_pngs(data, output):
    images = []
    search_from = 0
    while True:
        start = data.find(PNG_SIGNATURE, search_from)
        if start < 0:
            return images
        search_from = start + len(PNG_SIGNATURE)
        cursor = search_from
        chunks = []
        width = height = None
        while cursor + PNG_CHUNK_HEADER_SIZE + PNG_CHUNK_CRC_SIZE <= len(data):
            size, kind = struct.unpack_from(">I4s", data, cursor)
            payload_end = cursor + PNG_CHUNK_HEADER_SIZE + size
            end = payload_end + PNG_CHUNK_CRC_SIZE
            if end > len(data):
                break
            expected_crc = struct.unpack_from(">I", data, payload_end)[0]
            if zlib.crc32(data[cursor + PNG_CHUNK_LENGTH_SIZE:payload_end]) & PNG_CRC_MASK != expected_crc:
                break
            if not chunks:
                if kind != b"IHDR" or size != PNG_IHDR_SIZE:
                    break
                width, height = struct.unpack_from(">II", data, cursor + PNG_CHUNK_HEADER_SIZE)
            chunks.append(kind)
            cursor = end
            if kind == b"IEND":
                if size != PNG_IEND_SIZE or b"IDAT" not in chunks or not width or not height:
                    break
                filename = f"{start:08x}.png"
                output.mkdir(parents=True, exist_ok=True)
                content = data[start:end]
                (output / filename).write_bytes(content)
                images.append({
                    "file": filename, "offset": start, "size": len(content),
                    "width": width, "height": height,
                    "sha256": hashlib.sha256(content).hexdigest(),
                })
                search_from = end
                break


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("navigation", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    navigation = args.navigation.resolve(strict=True)
    region = navigation / "resources/app/au/eu"
    required = [navigation / name for name in (
        "libPresentationController.so", "libPathfinderApp.so", "libRenderSystem.so",
    )]
    required.append(region / "guidanceview/guidanceviewcommon_328x181.cff")
    for path in required:
        if not path.is_file():
            parser.error("Missing extracted input: " + str(path))
    args.output.mkdir(parents=True, exist_ok=False)
    report = {"navigation": str(navigation), "files": [], "guidance": [],
              "geometry_profiles": [], "anchors": {}}
    for path in sorted(navigation.rglob("*")):
        if not path.is_file():
            continue
        data = path.read_bytes()
        relative = path.relative_to(navigation).as_posix()
        report["files"].append({
            "path": relative, "size": len(data),
            "sha256": hashlib.sha256(data).hexdigest(),
        })
        if (path.parent in (region / "intersectionmap", region / "exitview") and
                path.suffix in (".kdx", ".evx")):
            report["geometry_profiles"].append(geometry_profile(data, relative))
        if path.parent == navigation and path.suffix == ".so":
            if path.name == "libPathfinderApp.so":
                report["native_style"] = native_style_evidence(data)
            strings = [(m.start(), m.group().decode("ascii"))
                       for m in re.finditer(rb"[\x20-\x7e]{6,}", data)]
            report["anchors"][relative] = [
                {"file_offset": offset, "text": value}
                for offset, value in strings if any(anchor in value for anchor in ANCHORS)
            ]
        if path.parent == region / "guidanceview" and path.suffix == ".xml":
            # ElementTree discards comments: examples inside comments are not active settings.
            root = ET.fromstring(data)
            report["guidance"].append({
                "path": relative,
                "archives": [e.attrib for e in root.iter("bitmaparchive")],
                "configs": [e.attrib for e in root.iter("config")],
                "drawing_order": [e.attrib for e in root.iter("drawingorder")],
                "bitmap_references": [e.attrib for e in root.iter("bitmap")],
                "prerendered_exit_views": [e.attrib for e in root.iter("prerenderedExitViews")],
                "components": [{
                    "attributes": e.attrib,
                    "positions": [p.attrib for p in e.findall("position")],
                    "configs": [c.attrib for c in e.findall("config")],
                    "show_at_dtm": [v.attrib for v in e.findall("show_at_dtm")],
                } for e in root.findall("component")],
                "blending": [e.attrib for e in root.findall("blending/parameter")],
            })
    archive = required[-1]
    report["carved_archive"] = archive.relative_to(navigation).as_posix()
    report["pngs"] = carve_pngs(archive.read_bytes(), args.output / "png")
    (args.output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"Inventoried {len(report['files'])} files; "
          f"{len(report['guidance'])} guidance XMLs; "
          f"{len(report['geometry_profiles'])} geometry profiles; "
          f"{len(report['pngs'])} CRC-validated PNGs")


if __name__ == "__main__":
    main()
