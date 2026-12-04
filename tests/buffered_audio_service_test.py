"""Independent APAP/IPC literals driving real service + FDK, loopback only."""
import ctypes
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import time

from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305

ROOT = Path(__file__).resolve().parents[1]
HEADER = struct.Struct('<IIIIQQII')
STATS = struct.Struct('<17Q6I')
# WAI v15 buffered configuration: format, bind/peer address records, data port,
# packet format, stream type, reserved, SETUP key.
CONFIG = struct.Struct('<Q24s24sIIII32s')
MAGIC, VERSION, SERVICE, MEDIA = 0x57414931, 15, 0xffffffff, 2


def address_record(family, host):
    # Independent literal layout: version byte, three zero bytes, LE scope, 16 address bytes.
    packed = socket.inet_pton(family, host)
    return bytes([4 if family == socket.AF_INET else 6, 0, 0, 0]) + bytes(4) + packed.ljust(16, b'\0')
KEY = bytes(range(32))
COOKIE = bytes.fromhex('0380808022000000048080801440140018000001f4000001f40005808080021190068080800102')
AAC = [bytes.fromhex(x) for x in
       (ROOT / 'tests/fixtures/wireless-media/aac-lc-48000-stereo.hex').read_text().splitlines()]


class Command(ctypes.LittleEndianStructure):
    _fields_ = [(n, ctypes.c_uint64) for n in ('request_id', 'due_ms', 'cookie_id')]
    _fields_ += [(n, ctypes.c_int64) for n in ('media_sample', 'from_sample', 'until_sample')]
    _fields_ += [(n, ctypes.c_uint32) for n in ('kind', 'rate', 'has_from', 'has_until', 'cookie_bytes')]
    _fields_ += [('cookie', ctypes.c_ubyte * 256), ('first_sample', ctypes.c_int64), ('first_present', ctypes.c_uint32)]
    _fields_ += [('by_sequence', ctypes.c_uint32)]


def record(sample, sequence, nonce, unit, extension=True, corrupt=False):
    header = struct.pack('>qI', sample, 48000) + sequence.to_bytes(3, 'big')
    # Format23, frame1024, inline MPEG-4 cookie, terminator, raw AAC.
    plain = bytes.fromhex('0201170802040012') + bytes([len(COOKIE)]) + COOKIE + b'\0' + unit if extension else unit
    nonce_bytes = struct.pack('<Q', nonce)
    sealed = ChaCha20Poly1305(KEY).encrypt(bytes(4) + nonce_bytes, plain,
                                          header[:12] if extension else header[4:12])
    if corrupt:
        sealed = sealed[:-1] + bytes([sealed[-1] ^ 1])
    packet = header + sealed + nonce_bytes
    return struct.pack('>I', len(packet) + 4) + packet


def rtp_record(sample, sequence, nonce, unit, extension=True, corrupt=False):
    # Independent legacy buffered RTP vector, inclusive BE16 length and raw AAC.
    header = struct.pack('>III', 0x80000000 | sequence,
                         (sample + 0x100000000 - 12 * 1024) & 0xffffffff, 0)
    nonce_bytes = struct.pack('<Q', nonce)
    sealed = ChaCha20Poly1305(KEY).encrypt(bytes(4) + nonce_bytes, unit, header[4:12])
    if corrupt:
        sealed = sealed[:-1] + bytes([sealed[-1] ^ 1])
    packet = header + sealed + nonce_bytes
    return struct.pack('>H', len(packet) + 2) + packet


def run(helper, apap=True, family=socket.AF_INET):
    host = '127.0.0.1' if family == socket.AF_INET else '::1'
    record = globals()['record'] if apap else rtp_record
    parent, child = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
    parent.setblocking(False)
    reserve = socket.socket(family)
    reserve.bind((host, 0))
    port = reserve.getsockname()[1]
    reserve.close()
    stats, events, acknowledgements = {}, [], {}
    previous = {}
    next_heartbeat = 0
    fd = child.fileno()

    def child_setup():
        os.dup2(fd, 3)

    def send(op, payload=b'', lane=MEDIA, stream=3):
        wire = HEADER.pack(MAGIC, VERSION, op, len(payload), 1, stream if lane == MEDIA else 0, lane, 0)
        parent.send(wire + bytes(STATS.size) + payload)

    def pump():
        nonlocal next_heartbeat, stats, previous
        if time.monotonic() >= next_heartbeat:
            send(3, lane=SERVICE)
            next_heartbeat = time.monotonic() + .1
        while True:
            try:
                wire = parent.recv(1024)
            except BlockingIOError:
                break
            magic, version, op, size, generation, stream, lane, reserved = HEADER.unpack_from(wire)
            assert (magic, version, generation, reserved) == (MAGIC, VERSION, 1, 0)
            assert len(wire) == HEADER.size + STATS.size + size
            if lane == SERVICE:
                continue
            assert lane == MEDIA and stream == 3
            fields = STATS.unpack_from(wire, HEADER.size)
            stats = dict(authenticated=fields[0], auth_failures=fields[2], delivered=fields[5],
                         decoded=fields[10], driver_bytes=fields[11], error=fields[-2])
            assert op != 4, stats
            for name in ('authenticated', 'delivered', 'decoded', 'driver_bytes'):
                assert stats[name] >= previous.get(name, 0), (name, stats, previous)
            previous = stats.copy()
            if op == 15:
                assert size == 8
                acknowledgements[struct.unpack_from('<Q', wire, HEADER.size + STATS.size)[0]] = stats.copy()
            else:
                assert size == 0
                events.append(op)

    def wait(predicate, seconds=5):
        until = time.monotonic() + seconds
        while not predicate():
            pump()
            assert process.poll() is None, ('helper exited', process.returncode)
            assert time.monotonic() < until, stats
            time.sleep(.002)

    def command(command, stream=3):
        if not apap:
            # Cross the RTP timestamp wrap. As on the wire (SETRATE rtpTime,
            # FLUSHBUFFERED flush*TS) the anchor and flush bounds are raw 32-bit
            # RTP timestamps; the service unwraps them like the packets. The
            # manager never sends first-audible on RTP; it stays on the timeline.
            offset = 0x100000000 - 12 * 1024
            if command.kind == 2:
                if command.rate:
                    command.media_sample = (command.media_sample + offset) & 0xffffffff
                if command.first_present:
                    command.first_sample += offset
            # Sequence bounds are raw 24-bit sequence numbers, not timestamps.
            if command.has_from and not command.by_sequence:
                command.from_sample = (command.from_sample + offset) & 0xffffffff
            if command.has_until and not command.by_sequence:
                command.until_sample = (command.until_sample + offset) & 0xffffffff
        send(14, bytes(command), stream=stream)
        if stream == 3:
            wait(lambda: command.request_id in acknowledgements)
            assert acknowledgements[command.request_id]['error'] == 0

    with tempfile.TemporaryFile() as log:
        process = subprocess.Popen([str(helper), '3', '1'], pass_fds=tuple({fd, 3}),
                                   preexec_fn=child_setup, stdout=log, stderr=log)
        child.close()
        tcp = None
        try:
            address = address_record(family, host)
            send(13, CONFIG.pack(0x800000, address, address, port, 0 if apap else 1, 103, 0, KEY))
            wait(lambda: 1 in events)
            send(6)
            wait(lambda: 9 in events)
            tcp = socket.create_connection((host, port))
            # Receive while stopped; fragmented prefixes/body and coalesced records.
            first = record(0, 0, 0, AAC[0])
            for i in range(len(first)):
                tcp.sendall(first[i:i + 1])
            tcp.sendall(b''.join(record(i * 1024, i, i, AAC[i % len(AAC)], i % 2 == 0)
                                 for i in range(1, 24)))
            until = time.monotonic() + .35
            wait(lambda: time.monotonic() >= until)
            assert stats['driver_bytes'] == stats['decoded'] == 0
            due = int(time.clock_gettime(time.CLOCK_MONOTONIC) * 1000) + 600
            command(Command(request_id=1, kind=2, rate=1, media_sample=0, due_ms=due))
            until = time.monotonic() + .3
            wait(lambda: time.monotonic() >= until)
            assert stats['driver_bytes'] == 0, ('played before anchor', stats)
            wait(lambda: stats.get('delivered', 0) == 24)
            assert stats['decoded'] == 24 * 1024 and stats['driver_bytes'] == 24 * 4096, stats
            # A stale generation command must not pause the active stream or ACK.
            command(Command(request_id=90, kind=2, rate=0), stream=2)
            command(Command(request_id=2, kind=2, rate=0))
            assert 90 not in acknowledgements
            before = stats['driver_bytes']
            tcp.sendall(record(24 * 1024, 24, 24, AAC[0], corrupt=True) +
                        record(24 * 1024, 25, 25, AAC[1]))
            until = time.monotonic() + .3
            wait(lambda: time.monotonic() >= until)
            assert stats['driver_bytes'] == before
            # Resume from an explicit new anchor; authentication failure is dropped.
            command(Command(request_id=3, kind=2, rate=1, media_sample=24 * 1024,
                            due_ms=int(time.clock_gettime(time.CLOCK_MONOTONIC) * 1000) + 100))
            wait(lambda: stats.get('delivered', 0) == 25)
            assert stats['auth_failures'] == 1
            # Bounded flush discards authenticated old timeline, keeps future PCM.
            command(Command(request_id=4, kind=2, rate=0))
            tcp.sendall(record(25 * 1024, 26, 26, AAC[2]) + record(26 * 1024, 27, 27, AAC[3]))
            command(Command(request_id=5, kind=3, has_until=1, until_sample=26 * 1024))
            command(Command(request_id=6, kind=2, rate=1, media_sample=25 * 1024,
                            due_ms=int(time.clock_gettime(time.CLOCK_MONOTONIC) * 1000) + 100))
            wait(lambda: stats.get('delivered', 0) == 26)
            # The fully flushed record is dropped undecoded.
            assert stats['decoded'] == 26 * 1024
            # Unsupported cookie is rejected without destroying the running lane.
            bad = Command(request_id=7, kind=1, cookie_id=42, cookie_bytes=2)
            bad.cookie[:2] = b'\x12\x10'
            send(14, bytes(bad))
            wait(lambda: 7 in acknowledgements)
            assert acknowledgements[7]['error'] != 0
            # Sample-accurate bounded flush leaves two pieces of one decoded AU.
            command(Command(request_id=8, kind=2, rate=0))
            before = stats['driver_bytes']
            sample = 27 * 1024
            tcp.sendall(record(sample, 28, 28, AAC[4]))
            command(Command(request_id=9, kind=3, has_from=1, has_until=1,
                            from_sample=sample + 100, until_sample=sample + 200))
            command(Command(request_id=10, kind=2, rate=1, media_sample=sample,
                            first_present=1, first_sample=sample + 20,
                            due_ms=int(time.clock_gettime(time.CLOCK_MONOTONIC) * 1000) + 100))
            wait(lambda: stats.get('delivered', 0) == 27)
            assert stats['driver_bytes'] - before == (1024 - 20 - 100) * 4
            # Repeated prefix flushes coalesce instead of exhausting the range table.
            command(Command(request_id=11, kind=2, rate=0))
            for index in range(20):
                command(Command(request_id=12 + index, kind=3, has_until=1,
                                until_sample=28 * 1024 + index))
            # An unbounded flush must not lose framing in a partially received record.
            old = record(29 * 1024, 29, 29, AAC[5])
            tcp.sendall(old[:len(old) // 2])
            until = time.monotonic() + .05
            wait(lambda: time.monotonic() >= until)
            command(Command(request_id=40, kind=3))
            command(Command(request_id=41, kind=2, rate=1, media_sample=30 * 1024,
                            due_ms=int(time.clock_gettime(time.CLOCK_MONOTONIC) * 1000) + 100))
            tcp.sendall(old[len(old) // 2:] + record(30 * 1024, 30, 30, AAC[6]))
            wait(lambda: stats.get('delivered', 0) == 28)
            if not apap:
                # Track change (2026-12-02 car log): pause, until-only flush of the
                # old timeline, then a new rtpTime that lies "before" the flush
                # bound on the 32-bit circle. The new track must still play.
                command(Command(request_id=50, kind=2, rate=0))
                track = 30 * 1024 - (1 << 30)
                before = stats['driver_bytes']
                tcp.sendall(record(track, 40, 40, AAC[0]) + record(track + 1024, 41, 41, AAC[1]))
                command(Command(request_id=51, kind=3, has_until=1, until_sample=31 * 1024))
                command(Command(request_id=52, kind=2, rate=1, media_sample=track,
                                due_ms=int(time.clock_gettime(time.CLOCK_MONOTONIC) * 1000) + 100))
                wait(lambda: stats.get('delivered', 0) == 30)
                assert stats['driver_bytes'] - before == 2 * 4096, stats
                # Track change (2026-12-03 car log): old-timeline records still
                # queued at the pause, an until-only flush over them, then a new
                # rtpTime ~1.8e9 samples "before" them. Unflushed, they would map
                # decades past the new anchor and hold the queue head forever.
                command(Command(request_id=60, kind=2, rate=0))
                stale = track + 2 * 1024
                tcp.sendall(record(stale, 42, 42, AAC[2]) + record(stale + 1024, 43, 43, AAC[3]))
                until = time.monotonic() + .05
                wait(lambda: time.monotonic() >= until)
                command(Command(request_id=61, kind=3, has_until=1, until_sample=stale + 2048))
                fresh = stale - 1800000000
                before = stats['driver_bytes']
                command(Command(request_id=62, kind=2, rate=1, media_sample=fresh,
                                due_ms=int(time.clock_gettime(time.CLOCK_MONOTONIC) * 1000) + 100))
                tcp.sendall(record(fresh, 44, 44, AAC[4]) + record(fresh + 1024, 45, 45, AAC[5]))
                wait(lambda: stats.get('delivered', 0) == 32)
                assert stats['driver_bytes'] - before == 2 * 4096, stats
                # Track change behind a large backlog (2026-12-03 car log: ~2 MB of
                # the old track drained at the 16-record decode budget delayed the
                # new track by 2.8 s). 3200 flushed records took ~1.9 s that way;
                # the drop budget clears them in a few passes. The 1 s bound keeps
                # margin for a loaded host while still failing the old behaviour.
                command(Command(request_id=70, kind=2, rate=0))
                backlog = fresh + 2 * 1024
                tcp.sendall(b''.join(record(backlog + i * 1024, 100 + i, 100 + i, AAC[i % len(AAC)])
                                     for i in range(3200)))
                until = time.monotonic() + .3
                wait(lambda: time.monotonic() >= until)
                command(Command(request_id=71, kind=3, has_until=1,
                                until_sample=backlog + 3200 * 1024))
                second = backlog - 1500000000
                before = stats['driver_bytes']
                started = time.monotonic()
                command(Command(request_id=72, kind=2, rate=1, media_sample=second,
                                due_ms=int(time.clock_gettime(time.CLOCK_MONOTONIC) * 1000) + 100))
                tcp.sendall(record(second, 3400, 3400, AAC[0]) +
                            record(second + 1024, 3401, 3401, AAC[1]))
                wait(lambda: stats.get('delivered', 0) == 34)
                assert time.monotonic() - started < 1.0, time.monotonic() - started
                assert stats['driver_bytes'] - before == 2 * 4096, stats
                # Captured track-change flush {flushUntilSeq, flushUntilTS} (2026-12-03
                # USB capture): sequence numbers continue across tracks while each
                # track starts a new RTP base. More track changes than flush slots,
                # alternating between two bases so every new track lies inside an
                # earlier track's timestamp range: each flush must be accepted and
                # each new track must play. As in the 2026-12-03 WLAN car log, each
                # new track opens with an authenticated empty record at the anchor
                # (38 bytes with the length prefix): it is a no-op, not an
                # authentication failure, and must not displace the first frame.
                current, sequence, delivered = second, 3402, 34
                failures = stats['auth_failures']
                for cycle in range(18):
                    rid = 200 + 3 * cycle
                    command(Command(request_id=rid, kind=2, rate=0))
                    old = current + 2 * 1024
                    tcp.sendall(record(old, sequence, sequence, AAC[2]) +
                                record(old + 1024, sequence + 1, sequence + 1, AAC[3]))
                    until = time.monotonic() + .02
                    wait(lambda: time.monotonic() >= until)
                    command(Command(request_id=rid + 1, kind=3, has_until=1, by_sequence=1,
                                    until_sample=sequence + 2))
                    wait(lambda: rid + 1 in acknowledgements)
                    assert acknowledgements[rid + 1]['error'] == 0, (cycle, acknowledgements[rid + 1])
                    current = second + 8 * 1024 if cycle % 2 else second - 1000000000
                    before = stats['driver_bytes']
                    command(Command(request_id=rid + 2, kind=2, rate=1, media_sample=current,
                                    due_ms=int(time.clock_gettime(time.CLOCK_MONOTONIC) * 1000) + 50))
                    marker = record(current, sequence + 2, sequence + 2, b'')
                    assert len(marker) == 38
                    tcp.sendall(marker +
                                record(current, sequence + 3, sequence + 3, AAC[0]) +
                                record(current + 1024, sequence + 4, sequence + 4, AAC[1]))
                    delivered += 2
                    wait(lambda: stats.get('delivered', 0) == delivered)
                    assert stats['driver_bytes'] - before == 2 * 4096, (cycle, stats)
                    assert stats['auth_failures'] == failures, (cycle, stats)
                    sequence += 5
            # Fill the bounded receive queue while paused. Control stays responsive
            # even when TCP flow control stops a much larger sender burst.
            command(Command(request_id=42, kind=2, rate=0))
            tcp.setblocking(False)
            future = record(999999999, 31, 31, AAC[7])
            burst = future * (12000000 // len(future))
            sent = 0
            until = time.monotonic() + 1.5
            while sent < len(burst) and time.monotonic() < until:
                try:
                    sent += tcp.send(burst[sent:sent + 65536])
                except BlockingIOError:
                    pump()
                    time.sleep(.002)
            assert 5000000 <= sent < len(burst), ('TCP receive bound', sent)
            command(Command(request_id=43, kind=2, rate=0))
            # The phone closes its data connection on pause (2026-12-03 car log).
            # Drain the paused ring, then EOF must end the data without failing
            # the lane (pump() rejects a failure event).
            command(Command(request_id=44, kind=3))
            tcp.close()
            tcp = None
            until = time.monotonic() + 1.5
            wait(lambda: time.monotonic() >= until)
            send(5)
            wait(lambda: 7 in events)
            send(8, lane=SERVICE)
            assert process.wait(timeout=5) == 0
        finally:
            if tcp:
                tcp.close()
            parent.close()
            if process.poll() is None:
                process.terminate()
                process.wait(timeout=5)
            log.seek(0)
            output = log.read().decode(errors='replace')
            assert 'AddressSanitizer' not in output and 'runtime error:' not in output, output
            if not sys.exc_info()[0]:
                assert 'buffered_audio peer_closed reason=eof' in output, output[-2000:]
            if sys.exc_info()[0]:
                print(output, file=sys.stderr)
    print(f'Type103 real FDK/TCP {"IPv4" if family == socket.AF_INET else "IPv6"} '
          f'({"APAP" if apap else "RTP with timestamp wrap"}): '
          'auth failure, stale generation, flush and cookie rejection PASS')


if __name__ == '__main__':
    run(Path(sys.argv[1]).resolve())
    run(Path(sys.argv[1]).resolve(), apap=False)
    # Wired type 103 listens on the USB IPv6 link (legacy RTP framing).
    run(Path(sys.argv[1]).resolve(), apap=False, family=socket.AF_INET6)
