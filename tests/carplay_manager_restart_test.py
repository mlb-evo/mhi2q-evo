"""Real supervisor retries a rejected worker, then authenticates a fresh one.

The endpoint is a raw host PTY, not the QNX resource manager or a real phone.
"""
import os
from pathlib import Path
import re
import signal
import sys
import tempfile
import time

from carplay_manager_session_test import Peer, packet, tlv, link


def wait_log(peer, text):
    deadline = time.monotonic() + 5
    while text not in peer.log.read_text():
        assert os.waitpid(peer.pid, os.WNOHANG)[0] == 0, 'supervisor exited early'
        assert time.monotonic() < deadline, 'supervisor log deadline: ' + text
        time.sleep(0.01)


def run(executable, lose_ready=False, change_syn=False, lose_signature_ack=False):
    with tempfile.TemporaryDirectory(prefix='cm-restart.') as temp:
        peer = Peer(executable, Path(temp), 'success', supervisor=True)
        try:
            peer.handshake()
            if lose_signature_ack:
                peer.identify()
                peer.send(0xaa00)
                peer.response(0xaa01)
                peer.send(0xaa02, tlv(0, b'\x11' * 20))
                peer.response(0xaa03, ack_final=False)
                for retry in range(2):  # Literal peer SYN retry count.
                    assert packet(peer.master) == peer.last_response_packet
            elif change_syn:
                # Same peer sequence, changed negotiated retransmit timeout.
                changed = bytes.fromhex('0104100000c8000002010a0002')
                os.write(peer.master, link(0xc0, peer.seq, peer.ack, 0, changed))
            else:
                peer.send(0x1d03)
            wait_log(peer, 'attempt=2 pid=')
            assert 'restart_fixture=state' not in peer.log.read_text(), 'premature provider reply'
            if lose_signature_ack:
                assert 'transport_failure=retry_exhausted retries=2' in peer.log.read_text()
            # Each fresh worker starts sequence negotiation and authentication anew.
            peer.seq, peer.ack = 7, 99
            peer.handshake()
            peer.identify()
            peer.send(0xaa00)
            assert peer.response(0xaa01)[6:] == tlv(0, b'C' * 4200)
            peer.send(0xaa02, tlv(0, b'\x11' * 20))
            assert peer.response(0xaa03)[6:] == tlv(0, b'SIGN')
            peer.send(0xaa05)
            assert not packet(peer.master)[1]
            wait_log(peer, 'restart_fixture=state epoch=1 value=1')
            if lose_ready:
                peer.unplug()
                peer.wait_exit(1)
            else:
                os.kill(peer.pid, signal.SIGTERM)
                # The shared runtime reports interrupted ownership after cleanup.
                peer.wait_exit(1)
                assert 'owner_lost reason=signal signal=15' in peer.log.read_text()
            text = peer.log.read_text()
            workers = re.findall(r'usb_attempt epoch=1 attempt=\d+ pid=(\d+)', text)
            assert len(workers) == 2 and len(set(workers)) == 2
            assert text.count('restart_fixture=state epoch=1 value=1') == 1
            assert 'value=2' not in text, 'setup failed before retry budget exhausted'
            if lose_ready:
                complete = text.index('restart_fixture=state epoch=1 value=1')
                stopped = text.index('restart_fixture=state epoch=1 value=5')
                error = text.index('restart_fixture=state epoch=1 value=6')
                assert complete < stopped < error, 'invalid provider state ordering after loss'
                assert 'attempt=3' not in text, 'authenticated session silently retried'

            for worker in workers:
                try:
                    os.kill(int(worker), 0)
                except ProcessLookupError:
                    pass
                else:
                    raise AssertionError('worker survived supervisor shutdown')
                assert not Path('/tmp/carplay-manager-id-' + worker).exists()
        finally:
            peer.close()
    print('USB supervisor: rejected/changed-SYN/lost-ACK attempt reaped, fresh auth on reopened PTY, shutdown/post-ready loss passed')


if __name__ == '__main__':
    executable = Path(sys.argv[1]).resolve()
    run(executable)
    run(executable, lose_ready=True)
    run(executable, change_syn=True)
    run(executable, lose_signature_ack=True)
