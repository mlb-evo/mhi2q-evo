"""Local BT ownership profile checks; never connect to the head unit."""
import hashlib

UNIFIED_MARKER = b'ownership=si-unified-manager-v1'
UNIFIED_PROFILE = 'cbt1-si-session-listener-v1'
BUILD_SOURCES = ('scripts/build_wireless_bundle.sh', 'scripts/bt_bootstrap_bundle.py',
                 'scripts/build_unified_manager_bootstrap.sh', 'scripts/prepare_bt_hook_host.py',
                 'scripts/build_bt_wireless_support.sh', 'scripts/generate_btstack_fingerprint.py',
                 'scripts/prepare_wireless_receiver.py', 'scripts/prepare_bt_wifi.py',
                 'tools/firmware/inspect_p5092_bt_phone_events.py',
                 'tools/firmware/emulate_p5092_sdp_lifecycle.py',
                 'tools/firmware/emulate_p5092_sdp_query.py')
HELPERS = ('carplay_audio_service', 'mfi_sap_helper', 'mfi_auth_helper',
           'identity_provider', 'bluetooth_handoff_helper', 'handoff-framework.json')


def write_images(build, output):
    """Embed the complete helpers for the sole SI-owned manager profile."""
    images = [('bw_audio_image', 'carplay_audio_service'),
              ('bw_sap_image', 'mfi_sap_helper'), ('bw_auth_image', 'mfi_auth_helper'),
              ('bw_identity_provider_image', 'identity_provider'),
              ('bw_handoff_image', 'bluetooth_handoff_helper'),
              ('bw_handoff_config_image', 'handoff-framework.json')]
    with output.open('w') as stream:
        for name, filename in images:
            stream.write('static const unsigned char ' + name + '[] = {' +
                         ','.join(map(str, (build / filename).read_bytes())) + '};\n')


def validate_unified(build, manifest):
    """Verify compiled ownership and complete helper bytes, without ready files."""
    if manifest.get('native_bt_bootstrap') != UNIFIED_PROFILE:
        raise ValueError('Unified BT bootstrap profile missing')
    hook = (build / 'libbt_wireless.so').read_bytes()
    if UNIFIED_MARKER not in hook:
        raise ValueError('Unified BT ownership marker missing')
    for name in ('libbt_wireless.so', *HELPERS):
        raw = (build / name).read_bytes()
        if not raw or hashlib.sha256(raw).hexdigest() != manifest.get(name):
            raise ValueError('Unified BT artifact mismatch: ' + name)
        if name != 'libbt_wireless.so' and raw not in hook:
            raise ValueError('Unified BT helper absent from hook: ' + name)
    receiver = (build / 'wireless_receiver').read_bytes()
    if not receiver or receiver in hook:
        raise ValueError('Unified BT hook must exclude the receiver image')


def validate_sources(root, manifest):
    hashes = manifest.get('bt_bootstrap_sources', {})
    if not all(name in hashes for name in BUILD_SOURCES):
        raise ValueError('Unified BT build-source hashes missing; rebuild bootstrap')
    for name, digest in hashes.items():
        path = root / name
        # Only project-relative paths are admitted as build evidence.
        if name.startswith('/') or '..' in path.parts:
            raise ValueError('Invalid BT build source path')
        if hashlib.sha256(path.read_bytes()).hexdigest() != digest:
            raise ValueError('BT source changed since build: ' + name)
