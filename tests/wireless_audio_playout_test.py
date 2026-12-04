"""Real host service/FDK over encrypted UDP; clocked PCM model, no HU/HMI.

WAI v6 and RTP layouts are independent literals. Synthetic keys and public AAC
vectors only. IPC carries configuration/control, never audio payload.
"""
import argparse
import json
import os
from pathlib import Path
import re
import socket
import struct
import subprocess
import time

from cryptography.hazmat.primitives.ciphers.aead import ChaCha20Poly1305

ROOT = Path(__file__).resolve().parents[1]
WAI_MAGIC, WAI_VERSION = 0x57414931, 15
READY, CONFIGURE, STATUS, FAILED, CLOSE, START, CLOSED, STOP, STARTED = range(1, 10)
SERVICE_LANE, MEDIA_LANE, CONTROL_FD = 0xffffffff, 2, 3
GENERATION, STREAM_GENERATION = 1, 3
HEADER = struct.Struct('<IIIIQQII')
STATS = struct.Struct('<17Q6I')
CONFIG = struct.Struct('<QIIIIIIIIII32s32s')
STAT_NAMES = ('authenticated authenticated_bytes auth_failures replays queue_drops '
              'delivered discarded_bytes dropped gap_samples control_packets '
              'decoded_samples driver_bytes play_at captured_samples sent_packets sent_bytes send_drops sample_rate origin anchored '
              'queued error reserved').split()
HEADER_BYTES = HEADER.size + STATS.size
IPC_KERNEL_SLOTS, QUEUE_SLOTS = 8, 87
AAC_FORMAT, RATE, SAMPLES, PCM_BYTES = 0x800000, 48000, 1024, 4096
RTP = struct.Struct('>BBHII')
RTP_FIXED, RTP_PAYLOAD_TYPE, RTP_SOURCE = 0x80, 0x64, 7
RTP_AAD_OFFSET = 4
WIRE_NONCE = struct.Struct('<Q')
KEY = bytes(range(32))
TIMESTAMP_ORIGIN = 0xfffff000  # Cross wrap in every scenario.
UNITS, PAUSE_AT, PAUSE_SECONDS, BURST_UNITS = 240, 80, .300, 4
LIVE_GAP_FRAMES, LIVE_ARRIVAL_DELAY_SECONDS = 18, .850
HEARTBEAT_SECONDS, SETUP_SECONDS, DRAIN_SECONDS = .2, 5, 2
MODEL_CAPACITY = 3072 * 10
SUMMARY = re.compile(r'pcm_model summary accepted=(\d+) processed=(\d+) discarded=(\d+) '
                     r'peak=(\d+) underruns=(\d+) recoveries=(\d+) terminal_underruns=(\d+)')
TICK = re.compile(r'pcm_model tick elapsed_us=(\d+) state=(\d+) queued=(\d+) '
                  r'partial=(\d+) processed=(\d+)')

DAMAGED_UNIT_INDICES = (50, 51)
DAMAGED_AAC_UNIT = bytes.fromhex("ffffffffffffffffffff")


def run(helper, scenario, output):
    missed_frames = LIVE_GAP_FRAMES if scenario == 'live_resume' else int(scenario == 'short_gap')
    timestamp_gap = round(PAUSE_SECONDS * RATE) if scenario == 'pause' else missed_frames * SAMPLES
    resumes_live = scenario == 'live_resume'
    expected_gap = 0 if resumes_live else timestamp_gap
    output.mkdir(parents=True, exist_ok=True)
    parent, child = socket.socketpair(socket.AF_UNIX, socket.SOCK_DGRAM)
    udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    reservations = [socket.socket(socket.AF_INET, socket.SOCK_DGRAM) for _ in range(2)]
    for endpoint in (parent, child):
        for option in (socket.SO_SNDBUF, socket.SO_RCVBUF):
            endpoint.setsockopt(socket.SOL_SOCKET, option,
                                (HEADER_BYTES + CONFIG.size) * IPC_KERNEL_SLOTS)
    parent.setblocking(False)
    for endpoint in reservations:
        endpoint.bind(('127.0.0.1', 0))
    ports = [endpoint.getsockname()[1] for endpoint in reservations]
    aac = [bytes.fromhex(line) for line in
           (ROOT / 'tests/fixtures/wireless-media/aac-lc-48000-stereo.hex').read_text().splitlines()]
    cipher = ChaCha20Poly1305(KEY)
    pending, received = [], []
    stats = {}
    heartbeat = 0
    process = None
    child_fd = child.fileno()
    send_lag = 0

    def child_setup():
        os.dup2(child_fd, CONTROL_FD)

    def command(op, lane=MEDIA_LANE, payload=b''):
        pending.append(HEADER.pack(WAI_MAGIC, WAI_VERSION, op, len(payload), GENERATION,
                                   STREAM_GENERATION if lane == MEDIA_LANE else 0, lane, 0)
                       + bytes(STATS.size) + payload)

    def pump():
        nonlocal heartbeat, stats
        now = time.monotonic()
        if now >= heartbeat:
            command(STATUS, SERVICE_LANE)
            heartbeat = now + HEARTBEAT_SECONDS
        while pending:
            try:
                assert parent.send(pending[0]) == len(pending[0])
            except BlockingIOError:
                break
            pending.pop(0)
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
            assert lane == MEDIA_LANE and stream == STREAM_GENERATION
            previous = stats
            stats = dict(zip(STAT_NAMES, STATS.unpack_from(wire, HEADER.size)))
            for name in ('authenticated', 'delivered', 'decoded_samples', 'driver_bytes'):
                assert stats[name] >= previous.get(name, 0)
            assert op != FAILED, (scenario, stats)
            assert op in (READY, STARTED, STATUS, CLOSED), op
            assert stats['queued'] <= QUEUE_SLOTS
            received.append(op)

    def wait_for(predicate, seconds):
        deadline = time.monotonic() + seconds
        while not predicate():
            pump()
            assert process.poll() is None, (scenario, 'service exited')
            assert time.monotonic() < deadline, (scenario, 'deadline', stats)
            time.sleep(.001)

    log_path = output / (scenario + '.log')
    try:
        with log_path.open('wb') as log:
            process = subprocess.Popen([str(helper), str(CONTROL_FD), str(GENERATION)],
                                       pass_fds=tuple({child_fd, CONTROL_FD}), preexec_fn=child_setup,
                                       stdout=log, stderr=log)
            child.close()
            for endpoint in reservations:
                endpoint.close()
            address = struct.unpack('<I', socket.inet_aton('127.0.0.1'))[0]
            command(CONFIGURE, payload=CONFIG.pack(AAC_FORMAT, address, address, *ports, 1000, 0, 0, 0, 102, 0, KEY, bytes(32)))
            wait_for(lambda: READY in received, SETUP_SECONDS)
            command(START)
            wait_for(lambda: STARTED in received, SETUP_SECONDS)
            pump()
            began = time.monotonic()
            for index in range(UNITS):
                batch_index = index // BURST_UNITS * BURST_UNITS if scenario == 'bursts' else index
                missing = missed_frames if index >= PAUSE_AT else 0
                gap = timestamp_gap if index >= PAUSE_AT else 0
                due = began + (batch_index * SAMPLES + gap) / RATE
                if gap and resumes_live:
                    # Hold the live suffix long enough to drain the modeled driver.
                    due += LIVE_ARRIVAL_DELAY_SECONDS
                wait_for(lambda: time.monotonic() >= due, SETUP_SECONDS)
                send_lag = max(send_lag, time.monotonic() - due)
                timestamp = TIMESTAMP_ORIGIN + index * SAMPLES + gap
                header = RTP.pack(RTP_FIXED, RTP_PAYLOAD_TYPE, index + missing, timestamp & 0xffffffff,
                                  RTP_SOURCE)
                nonce = WIRE_NONCE.pack(index)
                unit = (DAMAGED_AAC_UNIT if scenario == "damaged" and
                        index in DAMAGED_UNIT_INDICES else aac[index % len(aac)])
                wire = header + cipher.encrypt(bytes(4) + nonce, unit,
                                                header[RTP_AAD_OFFSET:]) + nonce
                assert udp.sendto(wire, ('127.0.0.1', ports[0])) == len(wire)
                pump()
            wait_for(lambda: stats.get('driver_bytes', 0) >= UNITS * PCM_BYTES + expected_gap * 4,
                     DRAIN_SECONDS)
            # Close before the final finite source drains: terminal starvation is
            # not counted as a sustained-flow defect. Retained bytes are discarded.
            command(CLOSE)
            wait_for(lambda: CLOSED in received, DRAIN_SECONDS)
            command(STOP, SERVICE_LANE)
            pump()
            assert process.wait(timeout=SETUP_SECONDS) == 0
        text = log_path.read_text()
        summaries = SUMMARY.findall(text)
        assert len(summaries) == 1, (scenario, 'missing model summary')
        model = dict(zip(('accepted', 'processed', 'discarded', 'peak', 'underruns', 'recoveries',
                          'terminal_underruns'),
                         map(int, summaries[0])))
        assert model['accepted'] == UNITS * PCM_BYTES + expected_gap * 4 == stats['driver_bytes']
        assert model['processed'] + model['discarded'] == model['accepted']
        assert model['peak'] == MODEL_CAPACITY and model['processed'] > 0
        assert model['terminal_underruns'] in (0, 1)
        assert stats['authenticated'] == stats['delivered'] == UNITS
        assert stats['decoded_samples'] == UNITS * SAMPLES
        assert stats['auth_failures'] == stats['replays'] == stats['queue_drops'] == stats['error'] == 0
        assert stats['dropped'] == 0
        assert 'stage=first_backpressure' in text
        assert 'service=exit keys=cleared queues=cleared' in text
        assert 'shutdown dropped-total=0' in text
        concealed = [int(value) for value in re.findall(r'aac_concealed_units=(\d+)', text)]
        assert concealed and max(concealed) == (len(DAMAGED_UNIT_INDICES)
                                                 if scenario == 'damaged' else 0)
        assert stats['gap_samples'] == expected_gap
        decoded_gaps = re.findall(r'audio_helper gap_samples=(\d+) action=fdk_conceal', text)
        assert decoded_gaps == ([str(expected_gap)] if expected_gap else [])
        live_gaps = re.findall(r'audio_helper gap_samples=(\d+) action=resume_live', text)
        assert live_gaps == ([str(timestamp_gap)] if resumes_live else [])
        assert model['underruns'] == model['recoveries'] == int(resumes_live), model
        if resumes_live:
            assert 'stage=refilled' in text
        timeline = ['elapsed_us,state,queued_bytes,plugin_partial_bytes,processed_bytes']
        timeline.extend(','.join(tick) for tick in TICK.findall(text))
        (output / (scenario + '.csv')).write_text('\n'.join(timeline) + '\n')
        result = {'scenario': scenario, 'scope': 'host real UDP/auth/FDK; clocked PCM MODEL, no HU',
                  'units': UNITS, 'audio_seconds': UNITS * SAMPLES / RATE,
                  'send_lag_max_ms': round(send_lag * 1000, 3),
                  'model_start_ms_from_open': [int(value) / 1000 for value in re.findall(
                      r'pcm_model start queued=30720 elapsed_us=(\d+)', text)],
                  'stats': stats, 'model': model}
        (output / (scenario + '.json')).write_text(json.dumps(result, indent=2) + '\n')
        print(json.dumps(result, indent=2))
        print('Clocked PCM playout: PASS ' + scenario)
    finally:
        if process is not None and process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=SETUP_SECONDS)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
        for endpoint in [parent, child, udp] + reservations:
            endpoint.close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--helper', type=Path,
                        default=ROOT / 'build/audio-playout-local/helper-PCM-MODEL')
    parser.add_argument('--output', type=Path, default=ROOT / 'build/audio-playout-local')
    args = parser.parse_args()
    for scenario in ('continuous', 'bursts', 'short_gap', 'pause', 'live_resume', 'damaged'):
        run(args.helper.resolve(), scenario, args.output.resolve())
