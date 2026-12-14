"""Verify the saved P5092 FilePlayer absolute-seek route without HU access."""
import argparse
from pathlib import Path
import json

from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF

MEDIA_SHA256 = 'b18cf3cdccd7288b43c609db2f170d5008a3af3aa57dfb642d12fc78c4d02c59'
# Selected stock ARM instructions, independent of the prototype implementation.
WORDS = {
    0x3049cc: 0xeddf0b09,  # reset loads the zero counter literal
    0x302dfc: 0xe280ae45,  # constructor payload at player +0x450
    0x302e9c: 0xe28a0008,  # payload member at +8
    0x3049d4: 0xedc00b4c,  # payload +0x130 = player +0x588
    0x3049f8: 0, 0x3049fc: 0,
    0x3050d4: 0xe2800e45,  # Initial handler -> player +0x450
    0x3050d8: 0xe2800008,  # payload +8
    0x3050dc: 0xeafffe39,  # Initial reset -> 3049c8
    0x3279e0: 0xe3a02017,  # setPlaybackURL submits request 23
    0x304204: 0xe3500017,  # playTrack distinguishes a new URL request
    0x304208: 0x0a000053,  # new URL -> increment ID at 30435c
    0x304360: 0xe3a0a001,  # increment low word by one
    0x304368: 0xe3a0b000,  # propagate carry, no additional high-word increment
    0x304374: 0xe2803d16,  # native URL ID object +0x580
    0x304378: 0xe2833008,  # ID payload +8
    0x304380: 0xe1c380d0,  # load both ID words
    0x304384: 0xe098800a,  # adds low word
    0x304388: 0xe0a9900b,  # adc high word
    0x30438c: 0xe1c380f0,  # persist new ID
    0x304390: 0xe1cd82f0,  # same ID used for track descriptor
    0x304254: 0xe1cd22d0,  # descriptor receives ID in r2/r3
    0x304268: 0xe88d1040,  # descriptor receives URL in stack argument
    0x263f14: 0xe1c420f8,  # descriptor stores 64-bit ID at +8
    0x263f18: 0xe59d1010,  # descriptor reads URL argument
    0x327fd8: 0xe59fc044,  # requestFullyQualifiedName event producer
    0x328008: 0xe3a02005,  # request event 5
    0x328014: 0xed838b04,  # requested ID retained in event
    0x323e30: 0xedc00b28,  # requested ID -> pending +0xa0
    0x323e48: 0xe5933064,  # requestFullyQualifiedName state slot
    0x36f364: 0xeaffff9b,  # stock reply cleanup -> request completion
    0x36f1dc: 0xe3a01005,  # FQN event kind
    0x33145c: 0xe590300c,  # state -> context
    0x331460: 0xe593000c,  # context -> player
    0x331464: 0xeaffd019,  # complete matching request
    0x323bac: 0xe5900384,  # active event pointer
    0x323bb4: 0x15900008,  # event kind
    0x3254ec: 0xe1500008,  # compare active kind
    0x325570: 0xeaffff24,  # release current event
    0x3252c8: 0xe5853384,  # clear active pointer
    0x33061c: 0xe12fff1e,  # FilePlayer states use an empty handler
    0x3329d8: 0xe590c008,  # responseFullyQualifiedName: listener count
    0x3329fc: 0xe1510003,  # select listener by request client ID
    0x332a40: 0xe59dc010,  # retain URL shared-pointer argument
    0x332a50: 0xe5911054,  # reply listener virtual slot
    0x36f334: 0xe58d6000,  # stock MSP caller passes retained string on stack
    0x305900: 0xeafff887,  # Paused setEntry -> 303b24
    0x305b7c: 0xeafff7e8,  # Playing setEntry -> 303b24
    0x305e84: 0xeafff726,  # Seeking setEntry -> 303b24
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
    0x2765c4: 0xe5903004,  # outer wrapper -> Cinemo implementation
    0x2765d4: 0xe5933010,  # implementation play virtual slot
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
    0x32d080: 0x32799c,
    0x30426c: 0x263f00,  # descriptor combines native ID and URL
    0x30427c: 0x2765c4,  # descriptor submitted to track wrapper
    0x32c404: 0x327fd8,
    0x36f1e0: 0x33145c,  # stock FQN completion
    0x36f340: 0x3329d8,  # stock fully-qualified-name reply path
    0x32c2e4: 0x327f78,
    0x303c68: 0x276618,
    0x26a230: 0x266158,
    0x26a890: 0x1d6e6c,
    0x4b91fc: 0x4a1c5c,
}
TABLES = {
    0x6d36d4: 0x3050cc,  # CFPInitial entry handler resets the counter
    0x6d5be0: 0x32c3b0,  # DSIMediaPlayer requestFullyQualifiedName
    0x6d5988: 0x323e1c,  # requestFullyQualifiedName event handler
    0x6d3acc: 0x305900,  # CFPPaused setEntry
    0x6d5994: 1005,       # setEntry request -> event handler
    0x6d5998: 0x323e54,
    0x6d3c3c: 0x305b7c,  # CFPPlaying setEntry -> 303b24
    0x6d3dac: 0x305e84,  # CFPSeeking setEntry -> 303b24
    0x6cbff8 + 0x20: 0x268940,
    0x6cbff8 + 0x10: 0x268b28,  # implementation play interception slot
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
    dynamic = DynamicELF(elf)
    states = [symbol for symbol in dynamic.symbols
              if symbol['name'].startswith('_ZTVN5media') and
              'CFP' in symbol['name'] and 'Factory' not in symbol['name']]
    if len(states) != 10:
        raise ValueError('Unexpected FilePlayer state inventory')
    for state in states:
        if dynamic.relocated_word(state['value'] + 8 + 0x64) != 0x33061c:
            raise ValueError('FilePlayer fully-qualified-name handler changed')
    base = 0x3041ac + elf.word(0x3043b0)
    if elf.string((base + elf.word(0x3043c8)) & 0xffffffff) != (
            '[CFPAbstractPlayerState] %s : new entry: id=%lli, url=%s'):
        raise ValueError('Unexpected native ID/URL diagnostic')
    return {
        'media_sha256': elf.sha256,
        'verified_words': len(WORDS) + len(TABLES),
        'verified_calls': len(CALLS),
        'entry_id': '64-bit native current URL entry ID; both words must match',
        'entry_origin': 'playTrack increments the native ID for request 23 and submits it with the URL',
        'entry_reuse': 'Initial-state handler resets the native counter to zero; IDs are not lifetime-unique',
        'seek_states': ['Paused', 'Playing', 'Seeking'],
        'fully_qualified_name': 'empty handler in all 10 FilePlayer state vtables; no URL lookup established',
        'position': 'DSI milliseconds, forwarded unchanged to the track seek job',
        'scope': 'Selected static ARM paths; no live URL, network or decoder execution',
    }


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('media', type=Path)
    print(json.dumps(inspect(parser.parse_args().media), indent=2))
