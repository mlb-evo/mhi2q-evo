# Renders the README demo GIF: stands in for BAPBridge on :19800, drives maneuver_render
# through a scripted route and asks for one PPM screenshot per frame (30 fps).
# Usage (macOS, after `make`), from an empty output dir:
#   python3 <repo>/maneuver_render/demo_sequence.py & sleep 0.5; <repo>/build/maneuver_render
#   for f in snap_*.ppm; do ln -s $f ${f##*_}; done   # snap counter outgrows %03d; order by label
#   ffmpeg -framerate 30 -pattern_type glob -i 'f*.ppm' -vf "fps=25,split[a][b];\
#     [a]palettegen=max_colors=128:stats_mode=diff[p];[b][p]paletteuse=dither=bayer:\
#     bayer_scale=4:diff_mode=rectangle" maneuver_demo.gif
import socket, struct, time

PKT = 48
HEADER_BYTES = 2
PAYLOAD_BYTES = PKT - HEADER_BYTES
TCP_PORT = 19800
CMD_MANEUVER, CMD_SCREENSHOT, CMD_SHUTDOWN, CMD_PROGRESS = 0x01, 0x02, 0x03, 0x06
MAN_FLAG_PROGRESS, PROGRESS_FLAG = 0x02, 0x20
MAN_ICON, MAN_DIRECTION, MAN_EXIT_ANGLE, MAN_JUNCTION_COUNT, MAN_JUNCTIONS = 0, 1, 2, 5, 6
MAN_PROGRESS_STATE, MAN_PROGRESS_LEVEL, MAN_PROGRESS_MODE = 42, 44, 45
ANGLE_BYTES = 2
FPS = 30
ICON_APPROACH, ICON_TURN, ICON_EXIT, ICON_ROUNDABOUT, ICON_ARRIVED = 1, 2, 5, 6, 7
FILL, BLINK_LOW = 1, 2

def pkt(cmd, flags=0, payload=b""):
    return bytes([cmd, flags]) + payload.ljust(PAYLOAD_BYTES, b"\0")

def maneuver(icon, angle=0, direction=0, junctions=(), level=16, state=FILL):
    p = bytearray(PAYLOAD_BYTES)
    p[MAN_ICON] = icon
    p[MAN_DIRECTION] = direction & 0xFF
    p[MAN_EXIT_ANGLE:MAN_EXIT_ANGLE + ANGLE_BYTES] = struct.pack(">h", angle)
    p[MAN_JUNCTION_COUNT] = len(junctions)
    for i, j in enumerate(junctions):
        p[MAN_JUNCTIONS + ANGLE_BYTES * i:MAN_JUNCTIONS + ANGLE_BYTES * (i + 1)] = struct.pack(">h", j)
    p[MAN_PROGRESS_STATE] = state
    p[MAN_PROGRESS_LEVEL] = level
    p[MAN_PROGRESS_MODE] = 1
    return pkt(CMD_MANEUVER, MAN_FLAG_PROGRESS | PROGRESS_FLAG, bytes(p))

def progress(level, state=FILL):
    return pkt(CMD_PROGRESS, PROGRESS_FLAG, bytes([level, 1, state]))

BLINK_HIGH = 3
BLINK_S = 0.6                   # BAPBridge ACTION_BLINK_INTERVAL_MS

def timeline(hold=0.8, fill=3.5, blink=3.0):
    """Per-frame (level, state): settle full, count down to 0, then blink at 0."""
    t = [(16, FILL)] * int(hold * FPS)
    n = int(fill * FPS)
    t += [(round(16 - 16 * f / (n - 1)), FILL) for f in range(n)]
    t += [(0, BLINK_LOW if int(f / FPS / BLINK_S) % 2 == 0 else BLINK_HIGH)
          for f in range(int(blink * FPS))]
    return t

ROUTE = [
    (dict(icon=ICON_APPROACH, junctions=(90, -90)), timeline(blink=0)),
    (dict(icon=ICON_TURN, angle=90, junctions=(-90, 0)), timeline()),
    (dict(icon=ICON_ROUNDABOUT, angle=0, junctions=(90, 45, 0, -45, -90)), timeline()),
    (dict(icon=ICON_EXIT, direction=1), timeline()),
    (dict(icon=ICON_ROUNDABOUT, angle=-90, junctions=(120, 80, 40, 0, -40, -90, -140)), timeline()),
    (dict(icon=ICON_TURN, angle=-135, junctions=(90, 30)), timeline()),
    (dict(icon=ICON_ARRIVED, direction=1), timeline(fill=2.5, blink=0) + [(0, FILL)] * int(2.5 * FPS)),
]

srv = socket.socket()
srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
srv.bind(("127.0.0.1", TCP_PORT))
srv.listen(1)
c, _ = srv.accept()
c.setblocking(False)

def drain():
    try:
        while c.recv(4096):
            pass
    except BlockingIOError:
        pass

time.sleep(1.5)
drain()
n = 0
for m, frames in ROUTE:
    c.sendall(maneuver(level=frames[0][0], state=frames[0][1], **m))
    last = frames[0]
    for f in frames:
        if f != last:
            c.sendall(progress(*f))
            last = f
        time.sleep(1 / FPS)
        c.sendall(pkt(CMD_SCREENSHOT, 0, b"f%04d" % n))
        n += 1
        drain()
time.sleep(0.5)
c.sendall(pkt(CMD_SHUTDOWN))
print("frames", n)
