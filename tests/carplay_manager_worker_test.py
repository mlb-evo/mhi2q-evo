"""Actual worker over a raw PTY: fragmented handshake and invalid peer input."""
import os
from pathlib import Path
import pty
import select
import sys
import termios
import time
import tty


def read_exact(fd, count, timeout=3):
    end = time.monotonic() + timeout
    result = b''
    while len(result) < count:
        left = end - time.monotonic()
        assert left > 0 and select.select([fd], [], [], left)[0], 'timeout'
        chunk = os.read(fd, count - len(result))
        assert chunk, 'unexpected EOF'
        result += chunk
    return result


def frame(flags, payload=b''):
    size = 9 if not payload else 10 + len(payload)
    head = bytes([255, 90, size >> 8, size & 255, flags, 7, 99, 0])
    return head + bytes([-sum(head) & 255]) + payload + (
        bytes([-sum(payload) & 255]) if payload else b'')


def run(executable, corrupt):
    master, slave = pty.openpty()
    tty.setraw(slave, termios.TCSANOW)
    reader, writer = os.pipe()
    devnull = os.open(os.devnull, os.O_WRONLY)
    actions = [(os.POSIX_SPAWN_CLOSE, reader),
               (os.POSIX_SPAWN_DUP2, writer, 3),
               (os.POSIX_SPAWN_DUP2, devnull, 2)]
    pid = os.posix_spawn(str(executable), [str(executable), '--usb-link-worker', os.ttyname(slave)],
                         os.environ, file_actions=actions)
    os.close(writer)
    os.close(devnull)
    try:
        assert read_exact(reader, 4) == b'\0\0\0\1'
        assert read_exact(master, 6) == bytes.fromhex('ff550200ee10')
        os.write(master, bytes.fromhex('ff5502'))
        os.write(master, bytes.fromhex('00ee10'))
        assert read_exact(reader, 4) == b'\0\0\0\2'
        syn = read_exact(master, 23)
        assert syn[4] == 0x80 and syn[9:-1] == bytes.fromhex('0101100007d001f404010a0002')
        incoming = frame(0xc0, bytes.fromhex('010410000000000000000a0002'))
        if corrupt:
            incoming = incoming[:-1] + bytes([incoming[-1] ^ 1])
        for value in incoming:
            os.write(master, bytes([value]))
        if not corrupt:
            assert read_exact(master, 9)[4] == 0x40
            assert read_exact(reader, 4) == b'\0\0\0\3'
        end = time.monotonic() + 3
        while True:
            result, status = os.waitpid(pid, os.WNOHANG)
            if result:
                assert os.WIFEXITED(status)
                assert os.WEXITSTATUS(status) == (1 if corrupt else 0)
                pid = 0
                break
            assert time.monotonic() < end, 'worker did not exit'
            time.sleep(0.01)
    finally:
        if pid:
            os.kill(pid, 9)
            os.waitpid(pid, 0)
        for fd in (master, slave, reader):
            os.close(fd)


if __name__ == '__main__':
    executable = Path(sys.argv[1]).resolve()
    run(executable, False)
    run(executable, True)
    print('carplay_manager: fragmented USB link and malformed checksum cases passed')
