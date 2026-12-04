"""Host-only sustained encrypted UDP load against the real sanitizer audio service.

Independent literal WAI v6/RTP layouts, synthetic keys, real FDK AAC, mock PCM.
No receiver/HMI or head-unit connection: this measures the isolated data process.
"""
import argparse
import json
import os
from pathlib import Path
import resource
import socket
import struct
import subprocess
import time

from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305

ROOT = Path(__file__).resolve().parents[1]
WAI_MAGIC, WAI_VERSION = 0x57414931, 15
READY, CONFIGURE, STATUS, FAILED, CLOSE, START, CLOSED, STOP, STARTED = range(1, 10)
MEDIA_LANE = 2
SERVICE_LANE, CONTROL_FD = 0xffffffff, 3
GENERATION = 1
HEADER = struct.Struct('<IIIIQQII')
STATS = struct.Struct('<17Q6I')
CONFIG = struct.Struct('<QIIIIIIIIII32s32s')
STAT_NAMES = ('authenticated authenticated_bytes auth_failures replays queue_drops '
              'delivered discarded_bytes dropped gap_samples control_packets '
              'decoded_samples driver_bytes play_at captured_samples sent_packets sent_bytes send_drops sample_rate origin anchored '
              'queued error reserved').split()
HEADER_BYTES = HEADER.size + STATS.size
IPC_KERNEL_SLOTS = 8
FORMATS = (16, 32768, 8388608)
QUEUE_SLOTS = 87
REPLAY_INTERVAL_PACKETS = 10
RATES = (16000, 48000, 48000)
SAMPLES = (160, 480, 1024)
PCM_BYTES = (320, 1920, 4096)
RTP = struct.Struct('>BBHII')
RTP_FIXED, RTP_PAYLOAD_TYPE, RTP_SOURCE = 0x80, 0x64, 7
RTP_AAD_OFFSET = 4
WIRE_NONCE = struct.Struct('<Q')
KEYS = tuple(bytes([lane + 1]) * 32 for lane in range(3))
HEARTBEAT_SECONDS = 0.2
DRAIN_SECONDS = 3.0


def run(helper, duration, output):
    output.mkdir(parents=True, exist_ok=True)
    parent, child = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
    # Match production wai_configure on both endpoints, including parent.
    for endpoint in (parent, child):
        for option in (socket.SO_SNDBUF, socket.SO_RCVBUF):
            endpoint.setsockopt(socket.SOL_SOCKET, option,
                                (HEADER_BYTES + CONFIG.size) * IPC_KERNEL_SLOTS)
    parent.setblocking(False)
    udp = [socket.socket(socket.AF_INET, socket.SOCK_DGRAM) for _ in FORMATS]
    reservations = []
    ports = []
    for _ in FORMATS:
        pair = []
        for _ in range(2):
            reservation = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            reservation.bind(('127.0.0.1', 0))
            pair.append(reservation.getsockname()[1])
            reservations.append(reservation)
        ports.append(pair)
    aac = [bytes.fromhex(line) for line in
           (ROOT / 'tests/fixtures/wireless-media/aac-lc-48000-stereo.hex').read_text().splitlines()]
    ciphers = [ChaCha20Poly1305(key) for key in KEYS]
    stats = [{} for _ in FORMATS]
    ready, closed = set(), set()
    sent, noise_sent, replay_sent = [0] * 3, [0] * 3, [0] * 3
    pending = []
    rss_kib, max_backlog = [], [0] * 3
    heartbeat = sample_at = 0.0
    ipc_pause_seconds = 0.8
    child_fd = child.fileno()

    def child_setup():
        os.dup2(child_fd, CONTROL_FD)

    def command(op, lane=SERVICE_LANE, payload=b''):
        pending.append(HEADER.pack(WAI_MAGIC, WAI_VERSION, op, len(payload), GENERATION,
                                   lane + 1 if lane != SERVICE_LANE else 0, lane, 0)
                       + bytes(STATS.size) + payload)

    def pump(read=True):
        nonlocal heartbeat
        now = time.monotonic()
        if now >= heartbeat:
            command(STATUS)
            heartbeat = now + HEARTBEAT_SECONDS
        while pending:
            try:
                assert parent.send(pending[0]) == len(pending[0])
            except BlockingIOError:
                break
            pending.pop(0)
        if not read:
            return
        while True:
            try:
                wire = parent.recv(HEADER_BYTES + CONFIG.size + 1)
            except BlockingIOError:
                break
            assert len(wire) == HEADER_BYTES, len(wire)
            magic, version, op, size, generation, stream, lane, reserved = HEADER.unpack_from(wire)
            assert (magic, version, size, generation, reserved) == (WAI_MAGIC, WAI_VERSION, 0,
                                                                  GENERATION, 0)
            if lane == SERVICE_LANE:
                assert op == STATUS and stream == 0
                continue
            assert lane < 3 and stream == lane + 1
            stats[lane] = dict(zip(STAT_NAMES, STATS.unpack_from(wire, HEADER.size)))
            assert op != FAILED, (lane, stats[lane])
            assert op in (READY, STARTED, STATUS, CLOSED), op
            if op == READY:
                ready.add(lane)
            if op == CLOSED:
                closed.add(lane)
            assert stats[lane]['queued'] <= QUEUE_SLOTS
            if sent[lane]:
                done = (stats[lane]['driver_bytes'] // PCM_BYTES[lane] if lane == 2
                        else stats[lane]['delivered'])
                max_backlog[lane] = max(max_backlog[lane], sent[lane] - done)

    def packet(lane, counter):
        header = RTP.pack(RTP_FIXED, RTP_PAYLOAD_TYPE, counter & 0xffff,
                          (counter * SAMPLES[lane]) & 0xffffffff, RTP_SOURCE)
        unit = aac[counter % len(aac)] if lane == 2 else b'\x01\x02\x03\x04' * (PCM_BYTES[lane] // 4)
        nonce = WIRE_NONCE.pack(counter)
        return header + ciphers[lane].encrypt(bytes(4) + nonce, unit,
                                              header[RTP_AAD_OFFSET:]) + nonce

    log_path = output / 'service.log'
    process = None
    before = resource.getrusage(resource.RUSAGE_CHILDREN)
    try:
        with log_path.open('wb') as log:
            process = subprocess.Popen([str(helper), str(CONTROL_FD), str(GENERATION)],
                                       pass_fds=tuple({child_fd, CONTROL_FD}), preexec_fn=child_setup,
                                       stdout=log, stderr=log)
            child.close()
            for reservation in reservations:
                reservation.close()
            address = struct.unpack('<I', socket.inet_aton('127.0.0.1'))[0]
            for lane in range(3):
                command(CONFIGURE, lane, CONFIG.pack(FORMATS[lane], address, address,
                                                     *ports[lane], 1000 if lane == MEDIA_LANE else 0, 0, 0, 0, (100, 101, 102)[lane], 0, KEYS[lane], bytes(32)))
            deadline = time.monotonic() + 5
            while len(ready) != 3:
                pump()
                assert process.poll() is None and time.monotonic() < deadline
                time.sleep(.001)
            for lane in range(3):
                command(START, lane)
            pump()
            began = time.monotonic()
            end = began + duration
            due = [began] * 3
            # Sustained real-time streams; middle third adds invalid AEAD load.
            # Withhold status reads for 800ms while keeping heartbeats/UDP flowing.
            while time.monotonic() < end:
                now = time.monotonic()
                elapsed = now - began
                pump(not duration * .7 <= elapsed < duration * .7 + ipc_pause_seconds)
                assert process.poll() is None, 'service exited under load'
                for lane in range(3):
                    if now < due[lane]:
                        continue
                    wire = packet(lane, sent[lane])
                    udp[lane].sendto(wire, ('127.0.0.1', ports[lane][0]))
                    sent[lane] += 1
                    due[lane] += SAMPLES[lane] / RATES[lane]
                    if sent[lane] % REPLAY_INTERVAL_PACKETS == 0:
                        udp[lane].sendto(wire, ('127.0.0.1', ports[lane][0]))
                        replay_sent[lane] += 1
                    if duration / 3 <= elapsed < duration * 2 / 3:
                        corrupt = bytearray(wire)
                        corrupt[-WIRE_NONCE.size - 1] ^= 1
                        for _ in range(12):
                            udp[lane].sendto(corrupt, ('127.0.0.1', ports[lane][0]))
                            noise_sent[lane] += 1
                if now >= sample_at:
                    rss_kib.append(int(subprocess.check_output(
                        ['ps', '-o', 'rss=', '-p', str(process.pid)], text=True).strip()))
                    sample_at = now + 1
                time.sleep(.001)
            deadline = time.monotonic() + DRAIN_SECONDS
            while time.monotonic() < deadline:
                pump()
                time.sleep(.002)
            for lane in range(3):
                command(CLOSE, lane)
            deadline = time.monotonic() + 2
            while len(closed) != 3:
                pump()
                assert process.poll() is None and time.monotonic() < deadline
                time.sleep(.002)
            command(STOP)
            pump()
            assert process.wait(timeout=5) == 0
        after = resource.getrusage(resource.RUSAGE_CHILDREN)
        cpu_seconds = ((after.ru_utime + after.ru_stime) -
                       (before.ru_utime + before.ru_stime))
        # Includes tiny ps sampling subprocesses; report this bound explicitly.
        result = {'scope': 'host sanitizer / real AAC / mock PCM; no HU',
                  'duration_seconds': duration, 'ipc_read_pause_seconds': ipc_pause_seconds,
                  'cpu_seconds_with_ps_sampling': round(cpu_seconds, 3),
                  'rss_kib_min': min(rss_kib), 'rss_kib_max': max(rss_kib),
                  'lanes': []}
        for lane in range(3):
            result['lanes'].append({'type': 100 + lane, 'sent': sent[lane],
                                    'invalid_sent': noise_sent[lane],
                                    'replay_sent': replay_sent[lane],
                                    'max_observed_backlog_packets': max_backlog[lane],
                                    **stats[lane]})
        (output / 'result.json').write_text(json.dumps(result, indent=2) + '\n')
        for lane in range(3):
            s = stats[lane]
            assert s['authenticated'] == sent[lane], (lane, 'valid UDP loss', result)
            assert s['delivered'] == sent[lane], (lane, 'delivery loss', result)
            assert s['queue_drops'] == s['gap_samples'] == s['error'] == 0, result
            assert s['auth_failures'] == noise_sent[lane], (lane, 'invalid UDP loss', result)
            assert s['replays'] == replay_sent[lane], (lane, 'replay UDP loss', result)
            if lane == 2:
                assert s['decoded_samples'] == sent[lane] * SAMPLES[lane], result
                assert s['driver_bytes'] == sent[lane] * PCM_BYTES[lane], result
            else:
                assert s['discarded_bytes'] == sent[lane] * PCM_BYTES[lane], result
        print(json.dumps(result, indent=2))
        print('Sustained three-lane encrypted audio load: PASS')
    finally:
        if process is not None and process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
        parent.close()
        child.close()
        for sock in udp + reservations:
            sock.close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--duration', type=float, default=120)
    parser.add_argument('--helper', type=Path,
                        default=ROOT / 'build/wireless-media-test/helper-MOCK-DRIVER')
    parser.add_argument('--output', type=Path, default=ROOT / 'build/wireless-audio-load')
    args = parser.parse_args()
    if args.duration < 6:
        parser.error('duration must be at least 6 seconds')
    run(args.helper.resolve(), args.duration, args.output.resolve())
