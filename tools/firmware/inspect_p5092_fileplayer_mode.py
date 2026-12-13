#!/usr/bin/env python3
"""Verify the saved P5092 FilePlayer playback-mode admission path; no HU access."""
import argparse
import json
from pathlib import Path
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF
from tools.firmware.inspect_p5092_fileplayer_seek import MEDIA_SHA256

# Pinned stock ARM instructions, independent of the Java adapter.
WORDS = {
    0x328158: 0xe3a02001,  # playback-mode request event 1
    0x328164: 0xe5836010,  # event retains requested mode
    0x323d40: 0xe5912010,  # dispatcher reads mode
    0x323d4c: 0xe5802080,  # pending request retains mode
    0x323d5c: 0xe5933054,  # current state handler slot 0x54
    0x304028: 0xe5936000,  # read pending requested mode
    0x304038: 0xe2502000,  # validate mode result
    0x30403c: 0x1a00000c,  # accepted -> notification branch
    0x304048: 0xe3a0cffa,  # asyncException requestType 1000
    0x304064: 0xe3a01001,  # complete request 1, including rejected case
    0x325f68: 0xe5902400,  # current playback mode-list storage
    0x325f88: 0xe5901404,  # current playback mode-list value
    0x325fd8: 0xe155000c,  # compare offered mode ID with requested ID
    0x325ffc: 0xe3e00000,  # absent ID -> -1
    0x326030: 0xe3e00000,  # absent list -> -1
    0x3329a8: 0xe593301c,  # accepted-mode listener slot
}
CALLS = {0x32c87c: 0x32812c, 0x304034: 0x326070,
         0x326074: 0x325f68, 0x30405c: 0x333778,
         0x304080: 0x33295c}


def inspect(path):
    elf = SavedELF(path, MEDIA_SHA256)
    for address, expected in WORDS.items():
        if elf.word(address) != expected:
            raise ValueError('Playback-mode gate mismatch at %#x' % address)
    for address, expected in CALLS.items():
        if elf.arm_bl_target(address) != expected:
            raise ValueError('Playback-mode call mismatch at %#x' % address)
    dynamic = DynamicELF(elf)
    states = [s for s in dynamic.symbols if s['name'].startswith('_ZTVN5media')
              and 'CFP' in s['name'] and 'Factory' not in s['name']]
    if len(states) != 10 or any(dynamic.relocated_word(s['value'] + 8 + 0x54) != 0x304008
                               for s in states):
        raise ValueError('Playback-mode state handler differs')
    base = 0x304034 + elf.word(0x304088)
    if elf.string((base + elf.word(0x30408c)) & 0xffffffff) != 'invalid playback mode':
        raise ValueError('Playback-mode rejection diagnostic differs')
    return {'media_sha256': elf.sha256, 'states_checked': len(states),
            'verified_words': len(WORDS), 'verified_calls': len(CALLS),
            'accepted': 'requested ID present in current native playback-mode list; updatePlaybackMode sent',
            'rejected': 'missing list or absent ID; asyncException errorCode=0 requestType=1000; no updatePlaybackMode; request completed',
            'scope': 'Static selected ARM paths. Does not establish live requested mode or list contents.'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('media', type=Path)
    print(json.dumps(inspect(parser.parse_args().media), indent=2))
