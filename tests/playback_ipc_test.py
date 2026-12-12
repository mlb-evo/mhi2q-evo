"""Independent plistlib vectors across real C manager/Java HMI loopback sockets."""
import os
from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as folder:
    root = Path(folder)
    messages = [
        {'item': {'Content-Location': 'https://example.invalid/video.mp4', 'Start-Position-Seconds': 12.5, 'uuid': 'queue-α'}},
        {'rate': 1.0}, {'kind': 'request', 'messageID': 2**64-1, 'time': {'value': 90999, 'timescale': 1000}}, {},
        {'item': {'Content-Location': 'file:///private/unsupported.mp4'}},
        {'kind': 'request', 'messageID': 'info-π'},
        {'kind': 'request', 'messageID': -7, 'property': 'seekableTimeRanges'},
        {'kind': 'request', 'messageID': 123, 'property': 'loadedTimeRanges'},
        {'messageID': 44},
        {'kind': 'request', 'messageID': {'unsupported': 'container'}},
        {'item': {'Content-Location': 'https://example.invalid/video.mp4', 'uuid': 'replacement'}},
        {'rate': 0.0},
    ]
    paths = []
    for i, message in enumerate(messages):
        path = root / str(i)
        path.write_bytes(plistlib.dumps(message, fmt=plistlib.FMT_BINARY)); paths.append(str(path))
    hmi_log = root / 'hmi.log'
    with hmi_log.open('w') as log:
        hmi = subprocess.Popen(sys.argv[2:], stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT)
        try:
            manager = subprocess.run([sys.argv[1], *paths, str(root)], capture_output=True, text=True, timeout=25)
            if manager.returncode:
                raise AssertionError(manager.stdout + manager.stderr + hmi_log.read_text())
            assert 'PLAYBACK_MANAGER_PASS' in manager.stdout
            hmi.communicate(b'q', timeout=8)
            if hmi.returncode or 'PLAYBACK_HMI_PASS' not in hmi_log.read_text():
                raise AssertionError(hmi_log.read_text())
        finally:
            if hmi.poll() is None: hmi.kill(); hmi.wait()
    def reply(name):
        header, body = (root / name).read_bytes().split(b'\r\n\r\n', 1)
        lines = header.split(b'\r\n')
        assert lines[0] == b'POST /command RTSP/1.0'
        headers = {key.lower(): value for key, value in (line.split(b': ', 1) for line in lines[1:])}
        assert headers[b'x-apple-streamid'] == b'3' and headers[b'cseq'] == b'1'
        assert headers[b'content-type'] == b'application/x-apple-binary-plist'
        assert int(headers[b'content-length']) == len(body)
        outer = plistlib.loads(body)
        assert set(outer) == {'params'} and set(outer['params']) == {'data'}
        return plistlib.loads(outer['params']['data'])
    assert reply('playing') == {'type': 'playbackState', 'name': 'playing', 'item': {'uuid': 'queue-α'}}
    assert reply('resumed') == reply('playing')
    assert reply('paused') == {'type': 'playbackState', 'name': 'paused'}
    assert reply('display-error') == {'type': 'error', 'error': {'domain': '', 'code': -12927}, 'uuid': 'queue-α'}, reply('display-error')
    assert reply('native-error') == reply('display-error') == reply('bridge-error')
    seek = {'kind': 'response', 'type': 'seek', 'messageID': 2**64-1}
    assert reply('seek') == seek and reply('seek-reopened') == seek
    info = reply('info')
    assert info['messageID'] == 'info-π' and info['kind'] == 'response' and info['type'] == 'playbackInfo'
    state = info['info']
    assert state['item'] == {'uuid': 'queue-α'}
    assert type(state['rate']) is float
    assert state['readyToPlay'] and state['playbackState'] == 'playing' and state['rate'] == 1
    # The fixture submits seek(90999) but has reported only native position 0.
    assert state['position'] == {'value': 0, 'timescale': 1000, 'flags': 1, 'epoch': 0}
    assert state['duration'] == {'value': 120000, 'timescale': 1000, 'flags': 1, 'epoch': 0}
    ranges = [{'start': state['position'], 'duration': state['duration']}]
    assert state['seekableTimeRanges'] == ranges
    assert not {'loadedTimeRanges', 'playbackLikelyToKeepUp', 'decodedFrameCount'} & state.keys()
    assert reply('property') == {'kind': 'response', 'type': 'property', 'messageID': -7,
                                 'key': 'seekableTimeRanges', 'value': ranges}
    assert reply('unknown-property') == {'kind': 'response', 'type': 'property', 'messageID': 123,
                                         'key': 'loadedTimeRanges'}
    for name, item in [('reconnected', {}), ('replaced', {'uuid': 'replacement'})]:
        state = reply(name)['info']
        assert state['item'] == item and not state['readyToPlay'] and state['rate'] == 0
        assert state['playbackState'] == 'loading'
        assert not {'position', 'duration', 'seekableTimeRanges'} & state.keys()
    print('Playback responses: real C/Java state, typed IDs/UUIDs, event envelopes, native times and stale-scope refusal PASS')
    print('Playback presentation: context requests/restores and missing-display-ACK deadline revoke permission PASS')
    print('Playback CPHB: real manager/Java sockets, deferred ACK, native ID/ms seek, same-ID reopen, socket preemption and Park revoke PASS')
