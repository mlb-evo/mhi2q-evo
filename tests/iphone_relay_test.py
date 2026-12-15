"""Independent FCUP sender and loopback HLS client. No external traffic."""
import http.client
from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile
from urllib.parse import urlsplit


def plist(value):
    return plistlib.dumps(value, fmt=plistlib.FMT_BINARY)


with tempfile.TemporaryDirectory() as temp:
    root = Path(temp)

    def send(file, message):
        body = plist({'params': {'data': plist(message)}})
        header = ('POST /command RTSP/1.0\r\nX-Apple-StreamID: 3\r\n'
                  f'Content-Length: {len(body)}\r\n\r\n')
        (root / file).write_bytes(header.encode() + body)

    def event(file):
        return plistlib.loads(plistlib.loads((root / file).read_bytes())['params']['data'])

    uuid = b'opaque-uuid'
    origin = 'https://example.invalid/video/master.m3u8?x=3'
    send('item', {'type': 'insertPlayQueueItem', 'item': {'uuid': uuid, 'Content-Location': origin}})
    send('seek', {'type': 'seek', 'kind': 'request', 'messageID': 'position',
                  'time': {'value': 2, 'timescale': 1}})
    master = (b'#EXTM3U\n'
              b'#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID="muxed",NAME="Audio,URI=main",DEFAULT=YES\n'
              b'#EXT-X-STREAM-INF:BANDWIDTH=200000,CODECS="hvc1.1.6.L93.B0,mp4a.40.2"\nhevc.m3u8\n'
              b'#EXT-X-STREAM-INF:BANDWIDTH=100000,CODECS="avc1.4d401f,mp4a.40.2"\nlevels/a?sig=7\n'
              b'#EXT-X-STREAM-INF:BANDWIDTH=40000,CODECS="mp4a.40.2"\naudio.m3u8\n')
    redirect = len(sys.argv) > 2 and sys.argv[2] == "redirect"
    unknown_codecs = len(sys.argv) > 2 and sys.argv[2] == "unknown-codecs"
    if unknown_codecs:
        master = master.replace(b'avc1.4d401f', b'unknown')
    variant = b'#EXTM3U\r\n#EXT-X-MAP:URI="init.mp4"\r\n#EXTINF:4,\r\n../part.ts?seq=5\r\n'
    segment = bytes(range(256)) * 1024
    resources = [master, variant, b'initial', segment]
    if redirect:
        resources.insert(1, None)
    for i, data in enumerate(resources, 1):
        send(f'response{i}', {'kind': 'response', 'type': 'unhandledURL', 'response': {
            'FCUP_Response_RequestID': i, 'FCUP_Response_StatusCode': 200, 'FCUP_Response_Data': data}})
    if redirect:
        send('response2', {'kind': 'response', 'type': 'unhandledURL', 'response': {
            'FCUP_Response_RequestID': 2, 'FCUP_Response_StatusCode': 302,
            'FCUP_Response_Headers': {'Location': '../../cdn/levels/playlist?token=8'}}})
    with subprocess.Popen([sys.argv[1]] + (["redirect"] if redirect else []), cwd=temp, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          text=True) as proc:
        def get(local, remote, i, partial=False, redirect_to=None):
            u = urlsplit(local)
            assert u.hostname == '127.0.0.1' and not u.query
            conn = http.client.HTTPConnection(u.hostname, u.port, timeout=4)
            conn.request('GET', u.path, headers={'Range': 'bytes=7-17'} if partial else {})
            for request_id, request_url in [(i, remote)] + ([(i + 1, redirect_to)] if redirect_to else []):
                print('next', file=proc.stdin, flush=True)
                assert proc.stdout.readline().strip() == 'sent'
                assert event('event') == {'type': 'unhandledURL', 'kind': 'request', 'item': {'uuid': uuid},
                                          'request': {'FCUP_Response_RequestID': request_id,
                                                      'FCUP_Response_URL': request_url,
                                                      'FCUP_Response_IsContentKeyRequest': False}}
            response = conn.getresponse()
            assert response.status == (206 if partial else 200)
            result = response.read()
            conn.close()
            return result

        url = proc.stdout.readline().strip()
        first = get(url, origin, 1).decode().splitlines()
        if unknown_codecs:
            assert len(first) == 8 and 'unknown' in first[4]
            variant_url = first[5]
        else:
            assert len(first) == 4 and 'avc1.4d401f' in first[2]
            variant_url = first[-1]
        assert 'NAME="Audio,URI=main"' in first[1]
        assert urlsplit(variant_url).path.endswith(".m3u8")
        redirected = 'https://example.invalid/cdn/levels/playlist?token=8' if redirect else None
        second = get(variant_url, 'https://example.invalid/video/levels/a?sig=7', 2,
                     redirect_to=redirected).decode().splitlines()
        base = 'https://example.invalid/cdn/' if redirect else 'https://example.invalid/video/'
        assert get(second[1].split('"')[1], base + 'levels/init.mp4', 3 + redirect) == b'initial'
        assert get(second[-1], base + 'part.ts?seq=5', 4 + redirect, True) == segment[7:18]
        assert proc.wait(timeout=4) == 0
        assert event('ack') == {'kind': 'response', 'messageID': 'position', 'type': 'seek'}
    print('FCUP: typed UUID, nested HLS, map, 256 KiB encrypted response, range, deferred seek, replay and Park PASS')
