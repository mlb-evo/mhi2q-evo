#!/usr/bin/env python3
"""Execute saved P5092 USB finalization with synthetic inputs; no HU access.

USB/COMM job submission, publications and strings are explicit mocks. This
verifies stock request/retirement decisions, not a physical host-mode transition.
"""
import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_si_manager import (
    Machine, OBJECT, EVENT, SHARED, GOT, CATEGORY, REGISTRY)
from tools.firmware.inspect_p5092_si_context import SI_HASH
from tools.firmware.inspect_p5092_wireless_path import SavedELF


def verify(path):
    si = SavedELF(path, SI_HASH)
    assert si.arm_bl_target(0x17fdb8) == 0x12629c
    assert si.word(0x17fda4) == 0xe3a03000
    assert si.word(0x17f490) == 0xe3a03013
    results = []
    for bus, port in ((1, 2), (2, 4)):
        m = Machine(si)
        handler, proxy, controller = OBJECT, EVENT, SHARED
        m.put(handler + 0x28, proxy)
        m.put(proxy + 0x4d8, 0)
        m.put(proxy + 0x3d4, 2)  # NEW connector, as in the P5092 capture.
        m.u.mem_write(proxy + 0x530, bytes((bus, port, 3)))
        m.put(GOT + 0xd8c, CATEGORY)
        m.put(CATEGORY + 0x38, 100)
        m.put(GOT + 0xe34, 0x1c5910)
        m.put(0x1c5910, controller)
        m.put(GOT + 0x584, REGISTRY)
        m.u.mem_write(REGISTRY, b'\x01')
        events, jobs, releases = [], [], []
        m.calls[0x169598] = lambda: m.ret(1)  # Configured app query.
        m.calls[0x17a264] = lambda: m.ret()   # Native USB service publication.
        m.calls[0x17d3b4] = lambda: m.ret()   # Device-list/connection publication.

        def emit():
            events.append(m.get(m.args()[1]))
            m.ret()

        def switch():
            assert m.args() == (handler + 0xd8, bus, port, 0)
            stack = m.u.reg_read(m.sp)
            assert m.get(stack) == proxy + 0x538  # Existing native descriptor.
            jobs.append({'bus': bus, 'port': port, 'switch_argument': 0})
            m.u.reg_write(m.regs[1], 1)
            m.ret(0x12345678)

        def release():
            assert m.args()[1] == m.get(proxy + 0x4e8)
            releases.append('native_media_app_release')
            m.ret()

        m.calls[0x12dc18] = emit
        m.calls[0x12629c] = switch
        m.calls[0x156214] = lambda: m.ret()  # Native string construction/destruction.
        m.calls[0x1565b8] = lambda: m.ret()
        m.calls[0x16a2ac] = lambda: m.ret(0)  # Removed-row lookup.
        m.calls[0x1762dc] = release
        m.run(0x17fc38, handler, 0, 0)
        assert m.get(handler + 0x30) == 2 and m.get(handler + 0x34) == 2
        assert bytes(m.u.mem_read(handler + 0x38, 8)) == bytes.fromhex('7856341201000000')
        assert len(jobs) == 1 and events == [18] and not releases
        m.run(0x17f2a8, handler, 1)
        assert events == [18] and m.get(handler + 0x30) == 2
        # Simulate retirement by the native job observer. Do not claim this
        # mocks the actual USB IO or exercises its job-ID matching callback.
        m.u.mem_write(handler + 0x38, bytes.fromhex('ffffffffffffffff'))
        m.put(handler + 0x34, 0xffffffff)
        m.put(handler + 0x50, 1)
        m.run(0x17f2a8, handler, 1)
        assert events == [18] and not releases
        m.put(handler + 0x50, 0)
        m.run(0x17f2a8, handler, 1)
        assert m.get(handler + 0x30) == 0 and events == [18, 19]
        assert releases == ['native_media_app_release']
        results.append({'native_events': events, 'switch_jobs': jobs,
                        'completion_requires_job_and_pending_retirement': True})
    return {'sha256': si.sha256, 'cases': results,
            'scope': 'Stock ARM finalize/completion; USB/COMM/publication/string IO mocked'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('si', type=Path)
    print(json.dumps(verify(parser.parse_args().si), indent=2))
