"""Offline consistency gate for the receiver video-SETUP bundle."""
import hashlib
import json
from bt_bootstrap_bundle import UNIFIED_PROFILE
from prepare_wireless_receiver import cluster_view_areas, INFO_DISPLAY_MAIN

MARKER = b'wireless-video-setup=1'
# Decoders are installed with the automatic video service, never this bundle.
SERVICE_DIR = '/mnt/app/root/hooks'
SERVICE_FILES = ['carplay_video_supervisor.sh', 'carplay_video_service', 'carplay_video_decoder', 'wireless_video_decoder']


def digest(data):
    return hashlib.sha256(data).hexdigest()


def profile(build, verify_hook=True):
    images = {}
    name = 'wireless_receiver'
    data = (build / name).read_bytes()
    if len(data) < 52 or data[:6] != b'\x7fELF\1\1' or data[18:20] != b'\x28\0' or MARKER not in data:
        raise ValueError('Not an ARM video-SETUP receiver: ' + name)
    images[name] = digest(data)
    info = (build / 'info-profile.json').read_bytes()
    displays = json.loads(info).get('displays', [])
    main = [d for d in displays if d.get('type') == INFO_DISPLAY_MAIN]
    if len(main) != 1 or (main[0].get('widthPixels'), main[0].get('heightPixels')) != (1024, 480):
        raise ValueError('Main display /info does not match decoder 1024x480')
    cluster = [d for d in displays if d.get('type') == 111]
    hook = build / 'libbt_wireless.so'
    argument = b'--video=both' if cluster else b'--video=main'
    if verify_hook and hook.exists() and argument not in hook.read_bytes():
        raise ValueError('Wireless hook video mode does not match /info; rebuild bundle')
    if not cluster:
        if len(displays) != 1:
            raise ValueError('Main-only profile must advertise exactly one display')
        images['info-profile.json'] = digest(info)
        return {'mode': 'service-main-only-v1', 'width': 1024, 'height': 480,
                'images': images, 'service_build': 'CARPLAY_VIDEO_MAIN=1',
                'limitations': ['cluster disabled for OMX isolation',
                                'HU integration unverified']}
    if len(cluster)!=1 or (cluster[0].get('widthPixels'),cluster[0].get('heightPixels'))!=(1440,455):
        raise ValueError('Cluster display /info does not match decoder 1440x455')
    expected = cluster_view_areas({'displays': [dict(cluster[0])]})['displays'][0]
    if any(cluster[0].get(key) != expected[key] for key in ('viewAreas', 'initialViewArea', 'adjacentViewAreas')):
        raise ValueError('Cluster viewAreas profile is missing; rebuild wireless bundle')
    images['info-profile.json'] = digest(info)
    return {'mode': 'service-video-setup-v1', 'cluster_width': 1440,
            'cluster_height': 455, 'width': 1024, 'height': 480,
            'images': images, 'service_build': 'CARPLAY_VIDEO_MAIN=1',
            'limitations': ['HU integration unverified',
                            'installed files do not prove service readiness or ABI compatibility']}


def validate(build, manifest):
    saved = manifest.get('video_profile')
    if saved is None:
        if MARKER in (build / "wireless_receiver").read_bytes():
            raise ValueError("Video-SETUP receiver requires a video profile; rebuild bundle")
        return None
    actual = profile(build, verify_hook=manifest.get('native_bt_bootstrap') != UNIFIED_PROFILE)
    if saved != actual:
        raise ValueError('Rebuild wireless video bundle: profile or artifact mismatch')
    return actual


def preflight_command():
    # Presence check only; authenticated SETUP verifies the running service via IPC.
    commands = []
    for name in SERVICE_FILES:
        commands.append('test -x ' + SERVICE_DIR + '/' + name +
                        ' || { echo "Missing video service executable: ' + name + '" >&2; exit 1; }')
    commands.append('test -f ' + SERVICE_DIR + '/carplay_video_auto.enabled' +
                    ' || { echo "Video service is not enabled" >&2; exit 1; }')
    return '; '.join(commands)
