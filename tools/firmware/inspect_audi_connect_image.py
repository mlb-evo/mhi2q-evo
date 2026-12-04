#!/usr/bin/env python3
"""Read a standard little-endian QNX6 app image; never mount/modify it.

Format references: Linux include/linux/qnx6_fs.h and fs/qnx6/{inode,dir}.c;
ReFirmLabs/qnx6-extractor (Mathew Evans). Supports this P5092 image layout,
not MMI3G's alternate superblock layout. Extracts regular files only.
"""

import argparse
import hashlib
import json
from pathlib import Path
import re
import stat
import struct


def crc32_be(data):
    crc = 0
    for byte in data:
        crc ^= byte << 24
        for _ in range(8):
            crc = ((crc << 1) ^ (0x04C11DB7 if crc & 0x80000000 else 0)) & 0xFFFFFFFF
    return crc


class Image:
    def __init__(self, path):
        self.file = open(path, "rb")
        self.size = Path(path).stat().st_size
        try:
            primary = self.superblock(8192)
            block_size = struct.unpack_from("<I", primary, 48)[0]
            blocks = struct.unpack_from("<I", primary, 60)[0]
            backup = self.superblock(12288 + block_size * blocks)
            self.sb = max((primary, backup), key=lambda b: struct.unpack_from("<Q", b, 8)[0])
            self.block_size = struct.unpack_from("<I", self.sb, 48)[0]
            self.blocks = struct.unpack_from("<I", self.sb, 60)[0]
            if self.block_size not in (512, 1024, 2048, 4096, 8192, 16384):
                raise ValueError("Unsupported block size")
            self.inodes = self.read_root(self.sb[72:152])
            self.longnames = self.read_root(self.sb[232:312])
        except BaseException:
            self.file.close()
            raise

    def read(self, offset, size):
        if offset < 0 or size < 0 or offset + size > self.size:
            raise ValueError("Read outside image")
        self.file.seek(offset)
        data = self.file.read(size)
        if len(data) != size:
            raise ValueError("Truncated image")
        return data

    def superblock(self, offset):
        data = self.read(offset, 512)
        magic, checksum = struct.unpack_from("<II", data)
        if magic != 0x68191122 or crc32_be(data[8:]) != checksum:
            raise ValueError(f"Invalid QNX6 superblock at {offset:#x}")
        return data

    def block(self, number):
        if number >= self.blocks:
            raise ValueError("Invalid block pointer")
        return self.read(12288 + number * self.block_size, self.block_size)

    def content(self, size, pointers, level):
        if not 0 <= level <= 5 or not 0 <= size <= self.size:
            raise ValueError("Invalid file dimensions")
        output = bytearray()

        def descend(pointer, depth):
            if len(output) >= size:
                return
            if pointer == 0xFFFFFFFF:
                raise ValueError("Unused pointer before file EOF")
            block = self.block(pointer)
            if depth == 0:
                output.extend(block[:size - len(output)])
            else:
                for child in struct.unpack(f"<{self.block_size // 4}I", block):
                    descend(child, depth - 1)
                    if len(output) >= size:
                        break

        for pointer in pointers:
            if len(output) >= size:
                break
            descend(pointer, level)
        if len(output) != size:
            raise ValueError("File data shorter than inode size")
        return bytes(output)

    def read_root(self, data):
        return self.content(struct.unpack_from("<Q", data)[0],
                            struct.unpack_from("<16I", data, 8), data[72])

    def inode(self, number):
        offset = (number - 1) * 128
        if number < 1 or offset + 128 > len(self.inodes):
            raise ValueError("Invalid inode number")
        data = self.inodes[offset:offset + 128]
        return {
            "inode": number, "size": struct.unpack_from("<Q", data)[0],
            "mode": struct.unpack_from("<H", data, 32)[0],
            "pointers": struct.unpack_from("<16I", data, 36), "level": data[100],
        }

    def data(self, inode):
        return self.content(inode["size"], inode["pointers"], inode["level"])

    def walk(self, number=1, path="", ancestors=()):
        if number in ancestors or len(ancestors) > 100:
            raise ValueError("Directory cycle/depth exceeded")
        inode = self.inode(number)
        if not stat.S_ISDIR(inode["mode"]):
            raise ValueError("Directory inode expected")
        data = self.data(inode)
        for offset in range(0, len(data), 32):
            entry = data[offset:offset + 32]
            child, length = struct.unpack_from("<IB", entry)
            if not child or not length:
                continue
            if length <= 27:
                name = entry[5:5 + length].decode("utf-8")
            elif length == 255:
                index = struct.unpack_from("<I", entry, 8)[0] * self.block_size
                count = struct.unpack_from("<H", self.longnames, index)[0]
                if not 0 < count <= 510 or index + 2 + count > len(self.longnames):
                    raise ValueError("Invalid long filename")
                name = self.longnames[index + 2:index + 2 + count].decode("utf-8")
            else:
                raise ValueError("Invalid directory entry")
            if name in (".", ".."):
                continue
            if "/" in name or "\\" in name or "\0" in name or not name:
                raise ValueError("Unsafe filename")
            full = f"{path}/{name}" if path else name
            info = self.inode(child)
            yield full, info
            if stat.S_ISDIR(info["mode"]):
                yield from self.walk(child, full, (*ancestors, number))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("output", type=Path, help="New local directory; contains index.json and selected files")
    parser.add_argument("--extract-regex", help="Regex against image-relative filenames")
    args = parser.parse_args()
    pattern = re.compile(args.extract_regex, re.I) if args.extract_regex else None
    # New output directory avoids following any pre-existing symlink during extraction.
    args.output.mkdir(parents=True, exist_ok=False)
    image = Image(args.image)
    entries = []
    try:
        for path, inode in image.walk():
            item = {"path": path, **{k: v for k, v in inode.items() if k != "pointers"}}
            if pattern and pattern.search(path) and stat.S_ISREG(inode["mode"]):
                data = image.data(inode)
                target = args.output / "files" / path
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(data)
                item["sha256"] = hashlib.sha256(data).hexdigest()
            entries.append(item)
        report = {
            "image": str(args.image.resolve()), "image_size": image.size,
            "superblock_serial": struct.unpack_from("<Q", image.sb, 8)[0],
            "block_size": image.block_size, "superblock_checksums_valid": True,
            "entries": entries,
        }
        (args.output / "index.json").write_text(json.dumps(report, indent=2) + "\n")
        print(f"Indexed {len(entries)} entries, extracted {sum('sha256' in e for e in entries)} files")
    finally:
        image.file.close()


if __name__ == "__main__":
    main()
