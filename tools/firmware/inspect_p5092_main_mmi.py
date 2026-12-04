#!/usr/bin/env python3
"""Hash-pinned main MMI window/routing anchors; reads saved ELF only."""
import argparse
import json
from pathlib import Path
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_wireless_integration import expect_words
from tools.firmware.inspect_p5092_loader import plt_import

AIRPLAY_SHA256 = '01c116b1674215daa0602d556a6d9b2eb48c2113ca294ea1f5d58787e3f656f2'
DM_SHA256 = 'bd4c042457d4b3c0b9b5f3bcf8ef1e64a30842435e7bc70b477237acaa5ef6ec'


def inspect(airplay_path, dm_path):
    airplay = SavedELF(airplay_path, AIRPLAY_SHA256)
    dm = SavedELF(dm_path, DM_SHA256)
    expect_words(airplay, {
        0x8c4dc: 0xe3a0303b, 0x8c4e0: 0xe58d3038,
        0x8bd78: 0xe5952024, 0x8bda4: 0xe3a01014,
        0x8bdcc: 0xe3a01007, 0x8bf18: 0xe3a01001,
        0x8b694: 0xe2505000, 0x8b698: 0x1a00000b,
        0x8b69c: 0xe1a00005,  # render returns the post result, including error
        0x8c284: 0xe3a00000, 0x8c288: 0xe28dd00c, 0x8c28c: 0xe8bd8030,
        # setVisibility logs and returns success without a Screen operation.
        0x7276c: 0xe12fff33, 0x72770: 0xe2505000, 0x72774: 0x1a00002b,
        0x7283c: 0xe12fff33, 0x72840: 0xeaffffcc,
        0x727ac: 0xe5d43058, 0x727b8: 0x0affffdd,
        # Command error callback returns to release/delete and the queue loop.
        0x2b7e0: 0xe2504000, 0x2b7e4: 0x1a000010,
        0x2b874: 0xeaffffe1,  # bad-frame report returns to receive continuation
    })
    render_calls = []
    for site in range(0x8b5c0, 0x8b73c, 4):
        if airplay.word(site) & 0xff000000 == 0xeb000000:
            render_calls.append(plt_import(airplay, airplay.arm_bl_target(site)))
    if render_calls != [
            'LogPrintF',
            '_ZN3dio13CScreenRender14CWindowBuffers21getWindowBufferHandleEPh',
            'screen_post_window', '__LogCategory_Initialize', '__get_errno_ptr',
            'strerror', 'LogPrintF', '__LogCategory_Initialize']:
        raise ValueError('Unexpected stock render calls')
    base = 0x8bcd8 + 8 + airplay.word(0x8c154)
    if airplay.string((base + airplay.word(0x8c158)) & 0xffffffff) != 'media':
        raise ValueError('Unexpected stock window class')
    group = airplay.string(airplay.word(0xbaa78))
    if group != 'dio_manager.airplay.qnx.screen_render':
        raise ValueError('Unexpected stock window group')
    expect_words(dm, {
        0x81a70: 0xe3a01014, 0x81b0c: 0xe7950004,
        0x81dcc: 0xe3130b01,  # usage bit0x400 selects an alternative window-source path
        0x81dd0: 0x1a000261,  # BNE to the CWindowSource branch at0x8275c
        0x3b270: 0xe5902024,  # isAvailable reads the displayable kind
        0x3b288: 0xe5902018, 0x3b294: 0xe590201c,
        0x3b2a8: 0xe2500000,  # availability checks source/renderer, not Screen visibility
        0x3bd3c: 0xe5903024, 0x3bd40: 0xe3530002,
        0x3bd44: 0x0a000001,  # setVisible reaches Screen only for kind2
        0x3bda0: 0xe3a01033,  # property51 on that conditional path
        0x7e1c8: 0xe3530098, 0x7e1cc: 0x1affffe0,
        0x7e284: 0xe3a03000, 0x7e294: 0xe3a01033,
        0x7e334: 0xe3a01098,  # property152 event hides source then stamps manager
    })
    manager_base = 0x7e13c + 8 + dm.word(0x7e5cc)
    manager = dm.string((manager_base + dm.word(0x7e5ec)) & 0xffffffff)
    if manager != 'All your base are belong to us!':
        raise ValueError('Unexpected DM manager acknowledgement')
    for elf, site, symbol in (
        (airplay, 0x8bdb0, 'screen_set_window_property_cv'),
        (airplay, 0x8bdd8, 'screen_set_window_property_cv'),
        (airplay, 0x8b690, 'screen_post_window'),
        (airplay, 0x2b870, 'ScreenStreamReportBadFrames'),
        (dm, 0x7e2a0, 'screen_set_window_property_iv'),
        (dm, 0x7e340, 'screen_set_window_property_cv'),
        (dm, 0x81a7c, 'screen_get_window_property_cv'),
        (dm, 0x81b10, 'atoi'),
        (dm, 0x81b84, '_ZNK12CDisplayable9getSourceEv'),
        (dm, 0x81ccc, '_ZN12CDisplayable12detachSourceEv'),
        (dm, 0x81cfc, 'screen_destroy_window'),
        (dm, 0x81fa4, '_ZN14CSurfaceSourceC1ERKP14_screen_window'),
        (dm, 0x43044, 'screen_create_stream'),
        (dm, 0x430bc, 'screen_consume_stream_buffers'),
        (dm, 0x427fc, 'screen_acquire_buffer'),
        (dm, 0x68310, '_ZNK12CDisplayable11isAvailableEv'),
    ):
        if plt_import(elf, elf.arm_bl_target(site)) != symbol:
            raise ValueError('Unexpected import at %#x' % site)
    return {
        'airplay_sha256': airplay.sha256, 'dm_sha256': dm.sha256,
        'stock_displayable': 59, 'stock_class': 'media', 'stock_group': group,
        'dm_numeric_id_routing': True,
        'dm_existing_source_replacement_branch': True,
        'dm_rgb_source': 'CSurfaceSource using consumed Screen stream buffers',
        'dm_rgb_source_usage_bit_clear': '0x400',
        'dm_displayable_availability_queries_screen_visibility': False,
        'dm_set_visible_screen_write_requires_kind': 2,
        'stock_render_calls': render_calls,
        'stock_render_checks_manager_or_visibility': False,
        'stock_render_recreates_window': False,
        'stock_command_loop_continues_after_render_error_callback': True,
        'dm_manager_property_event': 'hide source window; stamp acknowledgement; flush',
        'dm_manager_acknowledgement': manager,
        'visibility_scope': 'source-window property51 is not terminal composition proof',
        'scope': 'static anchors; managed RGB main window/adoption/focus require HU validation',
        'elf_executed': False,
    }


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('airplay', type=Path)
    parser.add_argument('displaymanager', type=Path)
    args = parser.parse_args()
    print(json.dumps(inspect(args.airplay, args.displaymanager), indent=2))
