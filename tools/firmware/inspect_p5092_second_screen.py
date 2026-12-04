#!/usr/bin/env python3
"""Recheck selected second-screen evidence in saved P5092 libairplay.so.

Host-only, standard library; never loads or executes the target ELF.
This checks static anchors, not concurrent decoding or cluster presentation.
"""

import argparse
import json
from pathlib import Path

from inspect_p5092_wireless_path import SavedELF


SHA256 = "01c116b1674215daa0602d556a6d9b2eb48c2113ca294ea1f5d58787e3f656f2"
INSTRUCTIONS = {
    0x8C4DC: (0xE3A0303B, "mov r3, #59"),
    0x8C4E0: (0xE58D3038, "str r3, [sp, #0x38]; config starts at sp+0x14"),
    0x8BD78: (0xE5952024, "ldr r2, [r5, #0x24]; window ID"),
    0x8BDA4: (0xE3A01014, "mov r1, #20; SCREEN_PROPERTY_ID_STRING"),
    0x85F54: (0xE3A00010, "mov r0, #16; new backend size"),
    0x85B8C: (0x030E35C6, "movweq r3, #0xe5c6; unknown property"),
    0x85B90: (0x034F3FFF, "movteq r3, #0xffff; -6714"),
}
CALLS = {
    0x85F5C: (0x19D20, "operator new(nothrow)"),
    0x85F64: (0x19DB0, "OmxVideoImpl constructor"),
    0x8C540: (0x1B814, "CScreenRender::config"),
    0x8BD2C: (0x19744, "screen_create_context"),
    0x8BD40: (0x1B808, "screen_create_window"),
    0x8BD5C: (0x19240, "screen_create_window_group"),
    0x8BD80: (0x1AD34, "sprintf numeric window ID"),
    0x8BDB0: (0x1B580, "screen_set_window_property_cv ID"),
    0x8756C: (0x196B4, "OMX_Init"),
    0x899A0: (0x1A9B0, "OMX_Deinit"),
    0x2B7B0: (0x1B4A8, "AES_CTR_Update"),
    0x2B7DC: (0x1A644, "ScreenStreamProcessData"),
}
PROPERTY_STRINGS = {
    0xAE49C: "avcc", 0xAE4AC: "widthPixels", 0xAE4C0: "heightPixels",
    0xAE4D8: "maxFPS", 0xAE4E8: "xOffset", 0xAE4F8: "yOffset",
    0xAE508: "windowWidth", 0xAE51C: "windowHeight",
}


def inspect(path):
    elf = SavedELF(path, SHA256)
    for address, (word, label) in INSTRUCTIONS.items():
        if elf.word(address) != word:
            raise ValueError("Instruction mismatch at %#x: %s" % (address, label))
    for address, (target, label) in CALLS.items():
        if elf.arm_bl_target(address) != target:
            raise ValueError("Call mismatch at %#x: %s" % (address, label))
    for address, name in PROPERTY_STRINGS.items():
        # Embedded constant CFString: runtime header followed by ASCII bytes.
        if elf.string(address + 8) != name:
            raise ValueError("Property string mismatch at %#x" % address)
    group = elf.string(elf.word(0xBAA78))
    if group != "dio_manager.airplay.qnx.screen_render":
        raise ValueError("Unexpected window group")
    return {
        "sha256": elf.sha256,
        "elf_executed": False,
        "verified_instructions": len(INSTRUCTIONS),
        "verified_calls": len(CALLS),
        "property_names": list(PROPERTY_STRINGS.values()),
        "stock_window_id": 59,
        "renderer_config_id_offset": "0x24",
        "window_group": group,
        "runtime_second_screen_verified": False,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("libairplay", type=Path)
    args = parser.parse_args()
    print(json.dumps(inspect(args.libairplay), indent=2))


if __name__ == "__main__":
    main()
