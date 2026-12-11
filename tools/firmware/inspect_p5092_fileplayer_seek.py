"""Verify the saved P5092 FilePlayer absolute-seek route without HU access."""
import argparse
from pathlib import Path
import json

from tools.firmware.inspect_p5092_wireless_path import SavedELF

MEDIA_SHA256 = 'b18cf3cdccd7288b43c609db2f170d5008a3af3aa57dfb642d12fc78c4d02c59'
# Selected stock ARM instructions, independent of the prototype implementation.
WORDS = {
    0x327fb4: 0xed828b04,  # event.entryID, both 32-bit words
    0x327fbc: 0xe5824018,  # event.position, unchanged milliseconds
    0x327fc0: 0xe3a02006,  # setEntry event 6
    0x323e6c: 0xedc00b2a,  # FilePlayer pending ID +0xa8
    0x323e78: 0xe58020b0,  # pending position +0xb0
    0x323e88: 0xe5933044,  # state setEntry virtual slot
    0x303b40: 0xe592e028,  # pending ID low
    0x303b48: 0xe590c588,  # active URL entry ID low
    0x303b58: 0xe15c000e,  # compare low words
    0x303ba4: 0xe15e0002,  # compare high words
    0x303bb8: 0xe151000c,  # selected/current entry low
    0x303bf0: 0xe152000e,  # selected/current entry high
    0x303c4c: 0xe3560000,  # reject negative position
    0x303c58: 0xe1a01006,  # position passed unchanged to wrapper
    0x276628: 0xe5933020,  # wrapper seek virtual slot
    0x268944: 0xe3a03001,  # queued command requires execution
    0x26894c: 0xe3a01006,  # pending seek operation 6
    0x2689a0: 0xe5835000,  # save position
    0x26a22c: 0xe5931000,  # consume pending position
    0x2661b8: 0xe3a01013,  # schedule track seek operation 19
    0x26a88c: 0xe5931000,  # position into TrackPlaybackService proxy
    0x1d6eb4: 0xe580701c,  # job position +0x1c
    0x1d7888: 0xe594201c,  # dispatch job position
    0x4b91f0: 0xe59d2020,  # service callback position
    0x4b91f4: 0xe3a03000,  # widen position to 64 bits
    0x4a1ca8: 0xe591102c,  # Cinemo track seek interface slot
}
CALLS = {
    0x32c2e4: 0x327f78,
    0x303c68: 0x276618,
    0x26a230: 0x266158,
    0x26a890: 0x1d6e6c,
    0x4b91fc: 0x4a1c5c,
}
TABLES = {
    0x6d5994: 1005,       # setEntry request -> event handler
    0x6d5998: 0x323e54,
    0x6d3c3c: 0x305b7c,  # CFPPlaying setEntry -> 303b24
    0x6d3dac: 0x305e84,  # CFPSeeking setEntry -> 303b24
    0x6cbff8 + 0x20: 0x268940,
    0x6c66e8: 0x1d7864,  # TrackPlaybackServiceJob_SeekToTime dispatcher
}


def inspect(path):
    elf = SavedELF(path, MEDIA_SHA256)
    for address, expected in {**WORDS, **TABLES}.items():
        if elf.word(address) != expected:
            raise ValueError('Stock seek route mismatch at %#x' % address)
    for address, target in CALLS.items():
        if elf.arm_bl_target(address) != target:
            raise ValueError('Stock call mismatch at %#x' % address)
    return {
        'media_sha256': elf.sha256,
        'verified_words': len(WORDS) + len(TABLES),
        'verified_calls': len(CALLS),
        'entry_id': '64-bit native current URL entry ID; both words must match',
        'position': 'DSI milliseconds, forwarded unchanged to the track seek job',
        'scope': 'Selected static ARM paths; no live URL, network or decoder execution',
    }


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('media', type=Path)
    print(json.dumps(inspect(parser.parse_args().media), indent=2))
