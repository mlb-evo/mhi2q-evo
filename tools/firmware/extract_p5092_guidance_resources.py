#!/usr/bin/env python3
"""Extract named PNG resources from locally saved P5092 guidance CFF archives.

Supports the observed single, uncompressed CFF v2/v3 layouts only. Does not connect
to a head unit, execute firmware, modify inputs or copy resources into Git.
"""

import argparse
import hashlib
import json
from pathlib import Path, PureWindowsPath
import struct
import xml.etree.ElementTree as ET
import zlib


CFF_MAGIC = 0xBEAF
CFF_HEADER_SIZE = 24
CFF_VERSION_2 = 2
CFF_VERSION_3 = 3
CFF_PROFILE_FLAGS = 0xFF
CFF_ARCHIVE_COUNT = 1
CFF_DIRECTORY_HEADER_SIZE = 8
CFF_INDEX_START = CFF_HEADER_SIZE + CFF_DIRECTORY_HEADER_SIZE
CFF_BUCKET_SIZE = 4
CFF_BUCKET_OFFSET_MASK = 0xFFFFFF
CFF_BUCKET_COUNT_SHIFT = 24
CFF_BUCKET_OFFSET_UNIT = 4
CFF_DIGEST_SIZE = 16
CFF_HASH_RECORD_SIZE = CFF_DIGEST_SIZE + 4
CFF_V2_MEMBER_HEADER = struct.Struct("<5I")
CFF_V3_MEMBER_HEADER = struct.Struct("<6I")
CFF_STORED_FLAGS = 0x800000
PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
PNG_CHUNK_HEADER = struct.Struct(">I4s")
PNG_CHUNK_LENGTH_SIZE = struct.calcsize(">I")
PNG_CRC_SIZE = 4
PNG_CRC_MASK = 0xFFFFFFFF
PNG_IHDR_SIZE = 13


def safe_name(name):
    path = PureWindowsPath(name)
    if not name or path.drive or path.root or any(p in ("", ".", "..") for p in name.replace("\\", "/").split("/")):
        raise ValueError("Unsafe archive name")
    if "\0" in name:
        raise ValueError("NUL in archive name")
    return Path(*path.parts)


def png_dimensions(data):
    if not data.startswith(PNG_SIGNATURE):
        raise ValueError("Missing PNG signature")
    cursor, dimensions, has_data = len(PNG_SIGNATURE), None, False
    while cursor + PNG_CHUNK_HEADER.size + PNG_CRC_SIZE <= len(data):
        size, kind = PNG_CHUNK_HEADER.unpack_from(data, cursor)
        payload = cursor + PNG_CHUNK_HEADER.size
        end = payload + size
        if end + PNG_CRC_SIZE > len(data):
            raise ValueError("Truncated PNG chunk")
        crc = struct.unpack_from(">I", data, end)[0]
        if zlib.crc32(data[cursor + PNG_CHUNK_LENGTH_SIZE:end]) & PNG_CRC_MASK != crc:
            raise ValueError("PNG CRC mismatch")
        if dimensions is None:
            if kind != b"IHDR" or size != PNG_IHDR_SIZE:
                raise ValueError("Missing PNG IHDR")
            dimensions = struct.unpack_from(">II", data, payload)
            if not all(dimensions):
                raise ValueError("Empty PNG")
        has_data |= kind == b"IDAT"
        cursor = end + PNG_CRC_SIZE
        if kind == b"IEND":
            if size or not has_data or cursor != len(data):
                raise ValueError("Invalid PNG end")
            return dimensions
    raise ValueError("Missing PNG end")


def read_cff(data):
    if len(data) < CFF_INDEX_START:
        raise ValueError("Truncated CFF header")
    magic, header, version, flags, size1, size2, archives, buckets, count = struct.unpack_from("<IHH6I", data)
    if (magic, header, flags, archives) != (
            CFF_MAGIC, CFF_HEADER_SIZE, CFF_PROFILE_FLAGS, CFF_ARCHIVE_COUNT):
        raise ValueError("Unsupported CFF profile")
    if version == CFF_VERSION_2:
        member_header = CFF_V2_MEMBER_HEADER
    elif version == CFF_VERSION_3:
        member_header = CFF_V3_MEMBER_HEADER
    else:
        raise ValueError("Unsupported CFF version")
    hashes = CFF_INDEX_START + buckets * CFF_BUCKET_SIZE
    directory = hashes + count * CFF_HASH_RECORD_SIZE
    if not buckets or not count or directory > len(data):
        raise ValueError("Invalid CFF index bounds")
    covered = []
    for i in range(buckets):
        value = struct.unpack_from("<I", data, CFF_INDEX_START + i * CFF_BUCKET_SIZE)[0]
        offset = (value & CFF_BUCKET_OFFSET_MASK) * CFF_BUCKET_OFFSET_UNIT
        length = value >> CFF_BUCKET_COUNT_SHIFT
        if not value:
            continue
        if not length or offset < hashes or (offset - hashes) % CFF_HASH_RECORD_SIZE:
            raise ValueError("Invalid CFF bucket")
        first = (offset - hashes) // CFF_HASH_RECORD_SIZE
        covered.extend(range(first, first + length))
    if sorted(covered) != list(range(count)):
        raise ValueError("CFF buckets do not cover each hash record once")
    members, names = [], set()
    for i in range(count):
        index = hashes + i * CFF_HASH_RECORD_SIZE
        digest = data[index:index + CFF_DIGEST_SIZE]
        record = struct.unpack_from("<I", data, index + CFF_DIGEST_SIZE)[0]
        if record < directory or record + member_header.size > len(data):
            raise ValueError("Invalid CFF member offset")
        fields = member_header.unpack_from(data, record)
        if version == CFF_VERSION_2:
            length, member_flags, reserved, size, offset = fields
        else:
            length, member_flags, reserved, size, second_size, offset = fields
            if second_size != size:
                raise ValueError("Unequal CFF v3 lengths are unsupported")
        end = record + member_header.size + length
        if end > len(data) or offset < end or size > len(data) - offset:
            raise ValueError("Invalid CFF member bounds")
        if (member_flags, reserved) != (CFF_STORED_FLAGS, 0):
            raise ValueError("Unsupported CFF member encoding")
        name = data[record + member_header.size:end].decode("ascii")
        safe_name(name)
        key = name.lower()
        if key in names or hashlib.md5(key.encode("ascii")).digest() != digest:
            raise ValueError("Duplicate name or CFF name digest mismatch")
        names.add(key)
        content = data[offset:offset + size]
        member = {"name": name, "offset": offset, "size": size,
                  "sha256": hashlib.sha256(content).hexdigest(),
                  "directory_offset": record, "directory_end": end}
        if name.lower().endswith(".png"):
            member["width"], member["height"] = png_dimensions(content)
        members.append(member)
    cursor = directory
    for member in sorted(members, key=lambda m: m["directory_offset"]):
        if member["directory_offset"] != cursor:
            raise ValueError("Noncontiguous CFF member directory")
        cursor = member["directory_end"]
    payload_start = cursor
    for member in sorted(members, key=lambda m: m["offset"]):
        if member["offset"] != cursor:
            raise ValueError("Overlapping or noncontiguous CFF payloads")
        cursor += member["size"]
    if cursor != len(data) or size1 != size2 or size1 != len(data) - payload_start:
        raise ValueError("CFF payload size mismatch")
    return members


def export_resources(navigation, output):
    region = navigation / "resources/app/au/eu"
    archives = {}
    for path in sorted((region / "guidanceview").glob("guidanceviewcommon_*.cff")):
        data = path.read_bytes()
        archives[path.name] = {"sha256": hashlib.sha256(data).hexdigest(),
                               "members": read_cff(data), "data": data}
    if not archives:
        raise ValueError("No guidance CFF archives")
    references = []
    for path in sorted((region / "guidanceview").glob("*.xml")):
        root = ET.fromstring(path.read_bytes())
        archive = root.find("bitmaparchive")
        if archive is None:
            continue
        archive_name = archive.attrib["filename"]
        members = {m["name"].lower(): m for m in archives[archive_name]["members"]}
        for element in root.iter():
            for attr in ("name", "fg_bitmap", "bg_bitmap"):
                name = element.get(attr, "")
                if not name.lower().endswith(".png"):
                    continue
                resolved = members.get(name.lower())
                references.append({"xml": path.name, "element": element.tag, "attribute": attr,
                                   "name": name, "archive": archive_name,
                                   "resolved": resolved["name"] if resolved else None})
    textures, texture_references = [], []
    for path in sorted((region / "exitview").glob("*.png")):
        data = path.read_bytes()
        width, height = png_dimensions(data)
        textures.append({"name": path.name, "sha256": hashlib.sha256(data).hexdigest(),
                         "size": len(data), "width": width, "height": height})
    texture_names = {t["name"] for t in textures}
    for path in sorted((region / "exitview").glob("*.evx")):
        for element in ET.fromstring(path.read_bytes()).iter("texture"):
            value = element.attrib["value"]
            texture_references.append({"profile": path.name, "parameter": element.attrib["name"],
                                       "value": value, "resolved": value in texture_names if value else None})
    output.mkdir(parents=True, exist_ok=False)
    for name, archive in archives.items():
        data = archive.pop("data")
        for member in archive["members"]:
            if "width" not in member:
                continue  # Do not export Windows thumbnail caches.
            target = output / Path(name).stem / safe_name(member["name"])
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data[member["offset"]:member["offset"] + member["size"]])
    for texture in textures:
        target = output / "exitview" / texture["name"]
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes((region / "exitview" / texture["name"]).read_bytes())
    report = {"archives": archives, "xml_references": references,
              "unresolved": [r for r in references if r["resolved"] is None],
              "exitview_textures": textures, "texture_references": texture_references}
    (output / "manifest.json").write_text(json.dumps(report, indent=2) + "\n")
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("navigation", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    report = export_resources(args.navigation.resolve(strict=True), args.output)
    print(json.dumps({"archives": len(report["archives"]),
                      "members": sum(len(a["members"]) for a in report["archives"].values()),
                      "png": sum("width" in m for a in report["archives"].values() for m in a["members"]),
                      "xml_references": len(report["xml_references"]),
                      "unresolved": len(report["unresolved"]),
                      "exitview_textures": len(report["exitview_textures"]),
                      "active_texture_references": sum(bool(r["value"]) for r in report["texture_references"]),
                      "unresolved_textures": sum(r["resolved"] is False for r in report["texture_references"])}))


if __name__ == "__main__":
    main()
