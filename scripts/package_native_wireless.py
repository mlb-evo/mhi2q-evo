#!/usr/bin/env python3
"""Build a complete LOCAL experimental replacement bundle. No HU transport."""
import argparse
import datetime
import hashlib
import json
from pathlib import Path
import secrets
import shutil
import struct
import subprocess
import sys
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import wireless_firewall as firewall
import wireless_video_bundle as video
import main_video_profile
from bt_bootstrap_bundle import validate_unified, validate_sources
import unified_manager_bundle as unified_bundle
import single_profile_bundle as single
import video_servicemgr
import stock_framework
from prepare_si_hook_host import prepare
from prepare_bt_hook_host import prepare as prepare_bt
from generate_si_intercepts_fingerprint import RANGES as SI_INTERCEPT_RANGES

SI_SHA = 'ac614c59f9b022b55151f2fef7983dca65631a2223830aa8ac83199305069239'
BT_SHA = 'bd0068b7323859637154d7d1badeadcd388bafd9e1011cfe640cd7b19cf43255'
PFS = firewall.PROFILES
RETIRED = ('PhoneHistory', 'IapHistory', 'WirelessDeviceInventory', 'WirelessConnectionManager', 'WirelessConnectionState', 'WirelessManagerState',
           'WirelessUsbIdentity', 'WirelessDeviceMetadata', 'WirelessUsbMetadata', 'PatchWirelessManager', 'WirelessKnobBridge', 'WirelessKnobTransport', 'MainMenuBridge', 'MainMenuController')

STARTUP_TRACE_CLASSES = (
    'com/luka/carplay/core/CarplayStartupTrace',
    'de/audi/app/terminalmode/smartphone/carplay/CarPlayDSIManager',
    'de/audi/app/terminalmode/smartphone/AbstractDSISmartphoneManager',
    'de/audi/app/terminalmode/dsi/AbstractDSIController',
    'de/audi/app/terminalmode/SmartphoneManager',
    'de/audi/app/terminalmode/statemachine/commands/StartService',
    'de/audi/app/terminalmode/dsi/carplay/DSICarplaySafeProxy',
    'de/audi/app/terminalmode/device/TMDeviceControl$SM$BaseState$DiscoveredState$Busy$SubsystemActive$ActivatingSubsystem',
    'de/audi/app/terminalmode/device/TMDeviceControl',
    'de/audi/app/terminalmode/device/PhysicalDevice',
    'de/audi/app/terminalmode/device/TMDeviceControl$SM$BaseState$DiscoveredState',
    'de/audi/app/terminalmode/device/TMDeviceControl$SM$BaseState$DiscoveredState$Busy$Connecting',
    'de/audi/app/terminalmode/device/TMDeviceControl$SM$BaseState$DiscoveredState$Busy$SubsystemActive',
    'de/audi/app/terminalmode/dsi/smartphoneintegration/SmartphoneIntegrationDSILifecycleController$SmartphoneIntegrationDSIController',
)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def require(value, message):
    if not value:
        raise ValueError(message)


def arm(path):
    data = path.read_bytes()
    require(data[:6] == b'\x7fELF\x01\x01' and data[18:20] == b'\x28\x00', 'Not ARM ELF: ' + str(path))


def validate_main_presentation(service, decoder):
    profile = main_video_profile.validate(service, decoder, True)
    require(profile == 'main-mmi-display-id59-v1',
            'Native wireless requires graphical main ID59 presentation')
    return profile


def validate_no_network_observer(hook, manifest):
    require('wireless_net_observer' not in manifest and
            b'network_observer=v1' not in hook and b'/tmp/wcp-net-' not in hook,
            'Retired automatic network observer present; rebuild the wireless bundle')


def validate_handoff_profile(build, manifest):
    handoff = manifest.get('bluetooth_handoff')
    if handoff is not None:
        require(handoff == 'p5092-native-comm-experimental-v1', 'Unsupported Bluetooth handoff profile')
        hook = (build / 'libbt_wireless.so').read_bytes()
        for name in ('bluetooth_handoff_helper', 'handoff-framework.json'):
            data = (build / name).read_bytes()
            require(hashlib.sha256(data).hexdigest() == manifest.get(name),
                    'Bluetooth handoff dependency mismatch: ' + name)
            require(data in hook, 'Bluetooth handoff dependency absent from hook: ' + name)
        require((build / 'handoff-framework.json').read_bytes() ==
                (ROOT / 'deploy/wireless/handoff/framework.json').read_bytes(),
                'Bluetooth handoff configuration differs from reviewed source')


def validate_java(path):
    with zipfile.ZipFile(path) as jar:
        names = jar.namelist()
        require(not any(any(n in name for n in RETIRED) for name in names), 'Retired Java projection in JAR')
        for cls in ('ScreenModule', 'CarplayVoiceButton'):
            require(any(name.endswith('/' + cls + '.class') for name in names), 'Independent Java missing: ' + cls)
        for cls in STARTUP_TRACE_CLASSES:
            require(cls + '.class' in names, 'Startup trace class missing: ' + cls)
        for name in names:
            if name.endswith('.class'):
                data = jar.read(name)
                require(data[:4] == b'\xca\xfe\xba\xbe' and struct.unpack_from('>H', data, 6)[0] <= 48,
                        'Java 1.4 class version mismatch: ' + name)


def validate_runtime_entry_proof(integration):
    key = 'runtime_constructor_and_%d_live_entries' % len(SI_INTERCEPT_RANGES)
    require(integration.get(key) == 'PASS', 'Current SI intercept coverage proof missing: ' + key)


def build_id(token):
    """Human-readable build identity shown by the GEM menu: commit, date and token prefix."""
    commit = subprocess.run(['git', 'rev-parse', '--short=10', 'HEAD'], cwd=ROOT,
                            capture_output=True, text=True).stdout.strip() or 'unknown'
    dirty = subprocess.run(['git', 'diff', '--quiet', 'HEAD'], cwd=ROOT).returncode != 0
    stamp = datetime.datetime.now(datetime.timezone.utc).strftime('%Y-%m-%d %H:%M UTC')
    return '%s%s %s build %s' % (commit, '-dirty' if dirty else '', stamp, token[:8])


def package(baseline):
    require(baseline is not None, 'Reviewed baseline is required')
    build = ROOT / 'build'
    native = build / 'si-wireless'
    wireless = build / 'unified-manager-bootstrap'
    manifest = json.loads((native / 'manifest.json').read_text())
    require(manifest['firmware_sha256'] == SI_SHA, 'SI firmware mismatch')
    for name in ('libsi_wireless.so', 'si_loader_launcher', 'smartphone_integrator.hook-host'):
        arm(native / name)
        require(sha(native / name) == manifest[name], 'SI artifact mismatch: ' + name)
    for path, digest in manifest['sources'].items():
        require(sha(ROOT / path) == digest, 'SI source changed since build: ' + path)
    for name, digest in manifest['oracles'].items():
        require(sha(build / 'si-wireless-check' / name) == digest, 'Oracle changed: ' + name)
    proofs = []
    for name, oracle in (('si-runtime-arm-verification.json', 'runtime-abi-oracle.so'),
                         ('si-runtime-optimized-arm-verification.json', 'runtime-optimized-abi-oracle.so')):
        report = json.loads((build / name).read_text())
        integration = report['integration']
        validate_runtime_entry_proof(integration)
        require(integration['wireless_stock_usb_dio_calls'] == 0 and
                integration['oracle_sha256'] == manifest['oracles'][oracle], 'Runtime oracle mismatch: ' + name)
        require(integration.get('foreign_native_callbacks_run_only_on_si'),
                'Native callback SI routing proof missing: ' + name)
        require(all(report.get('managed_gateway', {}).get(key) for key in (
                    'connect_alone_never_stops_usb_or_wlan_owner',
                    'connect_burst_and_cleanup_target_are_bounded',
                    'manual_disconnect_then_connect_both_transports',
                    'bt_autostart_cannot_take_usb_owner',
                    'connect_after_cleanup_uses_live_admission_revision')),
                'Connect admission/non-preemption proof missing: ' + name)
        require(report.get('managed_gateway', {}).get('already_attached_usb_unplug_preserves_running_wifi') and
                report.get('managed_gateway', {}).get('usb_removal_producer_preserves_running_wifi') and
                report.get('managed_gateway', {}).get('usb_removal_event_scope_and_usb_child_passthrough'),
                'USB removal producer proof missing: ' + name)
        require(report.get('managed_gateway', {}).get('repeated_usb_observation_keeps_running_phone_identity') and
                report.get('managed_gateway', {}).get('early_usb_remove_preserves_wlan_and_retires_physical_inventory'),
                'Repeated USB observation identity/physical cleanup proof missing: ' + name)
        require(report.get('managed_gateway', {}).get('usb_arrival_preserves_running_wifi_same_and_other_phone') and
                report.get('managed_gateway', {}).get('explicit_disconnect_after_usb_still_stops_wifi') and
                report.get('managed_gateway', {}).get('usb_foreign_phone_published_without_preemption') and
                report.get('managed_gateway', {}).get('same_phone_usb_observation_survives_teardown') and
                report.get('managed_gateway', {}).get('explicit_foreign_usb_selection_waits_for_cleanup') and
                report.get('managed_gateway', {}).get('user_ended_blocks_fresh_bt_epoch'),
                'Running wireless USB non-preemption proof missing: ' + name)
        require(report.get('logger_failure', {}).get('logger_failure_rejected_before_any_entry_patch'),
                'Logger return-value/failure regression missing: ' + name)
        require(report.get('entry_protection_refusal', {}).get('untouched_entry_protection_refusal_is_nonfatal'),
                'Untouched-entry refusal regression missing: ' + name)
        require(integration.get('prepared_host_initial_text_rx') and
                integration.get('prepared_host_sha256') == manifest['smartphone_integrator.hook-host'] and
                report.get('stock_host_refusal', {}).get('stock_host_refused_before_entry_patch'),
                'Prepared host proof mismatch: ' + name)
        require(all(r['rejected_before_any_entry_patch'] for r in report['reject_modified_executable_segment']),
                'Runtime fingerprint rejection failed')
        proofs.append(name)
    unicode_proof = json.loads((build / 'unicode-arm-verification.json').read_text())
    require(unicode_proof.get('status') == 'PASS' and
            unicode_proof.get('oracle_sha256') == manifest['oracles']['unicode-abi-oracle.so'] and
            len(unicode_proof.get('vectors', [])) == 8 and
            all(v.get('actual_destructor') for v in unicode_proof['vectors']),
            'Saved native Unicode ABI/lifetime proof missing or stale')
    proofs.append('unicode-arm-verification.json')
    wm = json.loads((wireless / 'bundle-manifest.json').read_text())
    validate_unified(wireless, wm)
    validate_sources(ROOT, wm)
    require(wm.get('network_iap_wireless_control') ==
            'validated-5703-4301-wifi-before-start-v2',
            'Network wireless control receiver bundle missing')
    require(wm.get('audio_receive') == 'service-owned-udp-apap-tcp-v4', 'Service-owned UDP/APAP audio backend missing')
    require(wm.get('audio_ipc') == 'wai13-role-streams-v13', 'Current session audio control/key IPC missing')
    require(wm.get('audio_prepare_order') == 'stream-prepare-hmi-ack-driver-prepare-v4',
            'Current stream/HMI/driver preparation order missing')
    require(wm.get('audio_timeout_policy') == 'independent-service-publication-ack-driver-v1',
            'Independent audio preparation/ACK deadlines missing')
    require(wm.get('connection_diagnostics') == 'bounded-channel-history-v1',
            'Current connection-failure diagnostics missing')
    require(wm.get('audio_socket_contract') == 'qnx-fcntl-nonnegative-v1',
            'Current QNX audio socket contract missing')
    require(wm.get('dsicarplay') == 'p5092-native-active-v1', 'Native DSICarplay profile missing')
    startup = 'si-manager-listener-hmi-start-v1'
    require(wm.get('native_startup') == startup, 'Native RECORD startup sequencing missing')
    require(wm.get('native_device_name') == 'p5092-bt-remote-name-request-token-v3', 'Native phone-name transport missing')
    require(wm.get('startup_diagnostics') == 'bt-tcp-monotonic-v1',
            'Current BT/TCP startup diagnostics missing')
    require(wm.get('application_resource_send_completion') == 'socket-write-v1',
            'Application mode/UI write completion missing')
    require(wm.get('main_video_recovery') == 'main-uuid-idr-routing-v1',
            'Main IDR routing missing')
    require(wm.get('sap_lifecycle') == 'nonblocking-job-control-epoch-v1',
            'Nonblocking SAP lifecycle missing')
    require(wm.get('video_owner_liveness') == 'nonblocking-close-cooperative-open-v1',
            'Current video owner liveness missing')
    require(wm.get('native_si') == 'p5092-csi1-native-v1', 'Native receiver profile missing')
    require(wm.get('native_si_disconnect_policy') == 'enforce-mmi-disconnect-v1',
            'Receiver MMI disconnect contract mismatch')
    require(wm.get('siri_duplex') == 'speech-recognition-opus16-24-48-voice16-v2' and
            wm.get('audio_ipc') == 'wai13-role-streams-v13',
            'Current Siri duplex output and IPC missing')
    require(wm.get('microphone_uplink') == 'speech-telephony-opus16-24-48-input-rtp-v3',
            'Current Siri microphone uplink missing')
    require(wm.get('audio_pcm_playout') == 'full-start-capacity-lookahead-refill-underrun-v2',
            'Current media refill recovery missing')
    for name in ('OPUS-COPYING', 'FDK-AAC-NOTICE', 'fdk-aac-2.0.3-source.tar.gz'):
        require(sha(wireless / name) == wm[name], 'Decoder redistribution artifact mismatch: ' + name)
    validate_handoff_profile(wireless, wm)
    require(wm.get('wireless_ports.h') == sha(firewall.PORTS), 'Firewall/receiver port policy mismatch')
    video.validate(wireless, wm)
    require(wm.get('iap2_media_remote') == 'reference-hid-start-after-subscriptions-v1',
            'Current iAP2 HID startup missing')
    hook = (wireless / 'libbt_wireless.so').read_bytes()
    managed_sources = unified_bundle.sources(ROOT, baseline, (native / 'libsi_wireless.so').read_bytes())
    core = managed_sources['carplay_manager'].read_bytes()
    require(b'connection_diagnostics=bounded-channel-history-v1' in core,
            'Embedded receiver connection diagnostics missing')
    require(b'network_iap_schedule stage=completed' in core and
            all(name in core for name in (b'iap2_scheduler_next', b'iap2_scheduler_complete',
                                          b'iap2_scheduler_finish')) and
            b'network_iap_control endpoint=current_receiver' in core,
            'Embedded shared iAP2 scheduler, wireless control or endpoint transfer missing')
    # Media buttons use AirPlay Eso_Playback on both transports; no iAP2 HID.
    require(b'network_iap_hid' not in core and b'dsicarplay=media_written value=' in core,
            'Wireless media must use the AirPlay Eso_Playback event command')
    require(b'wireless_phone_name stage=published source=bt_remote_name' in hook,
            'Embedded stock Bluetooth Remote Name reader missing')
    require(b'bt_startup stage=start_sdk_submit' in hook and
            b'bt_startup stage=start_transport_ack' in hook and
            b'network_tcp_decision' in core, 'Embedded startup trace missing')
    require(b'video_owner_close stage=begin' in core and
            b'video_owner_close stage=complete' in core and
            b'video_owner_open mono_ms=' in core, 'Embedded video owner diagnostics missing')
    require(b'dsicarplay=command_write_timeout' in core,
            'Embedded mode/UI write policy missing')
    require(b'network_sap stage=start ' in core and
            b'network_sap stage=complete ' in core and
            b'network_sap stage=cancel ' in core, 'Embedded SAP lifecycle diagnostics missing')
    validate_no_network_observer(hook, wm)
    for name in ('bt_loader_launcher', 'libbt_wireless.so', 'wireless_receiver',
                 'mfi_auth_helper', 'mfi_sap_helper', 'identity_provider', 'carplay_audio_service'):
        require(sha(wireless / name) == wm[name], 'Receiver artifact mismatch: ' + name)
    validate_java(build / 'carplay_hook.jar')
    sources = {
        'smartphone_integrator.hook-host': native / 'smartphone_integrator.hook-host',
        'libsi_wireless.so': native / 'libsi_wireless.so',
        'si_loader_launcher': native / 'si_loader_launcher',
        'libbt_loader_probe.so': wireless / 'libbt_wireless.so',
        'bt_loader_launcher': wireless / 'bt_loader_launcher',
        'carplay_hook.jar': build / 'carplay_hook.jar',
        # Stock SI and btstack come from the firmware app.img (native_wireless_recovery).
        'smartphone_integrator.original': ROOT / 'build/native-wireless-recovery/smartphone_integrator',
        'btstack.original': ROOT / 'build/native-wireless-recovery/btstack',
        'install_native_wireless.sh': ROOT / 'deploy/native_wireless/install_native_wireless.sh',
        'OPUS-COPYING': wireless / 'OPUS-COPYING',
        'FDK-AAC-NOTICE': wireless / 'FDK-AAC-NOTICE',
        'WIFI-SHA1-NOTICE': wireless / 'WIFI-SHA1-NOTICE',
        'pc.stock.cksum': wireless / 'pc.stock.cksum',
        'uaputl.stock.cksum': wireless / 'uaputl.stock.cksum',
        'carplay_audio_service': wireless / 'carplay_audio_service',
    }
    sources.update(managed_sources)
    # Codec sources remain in the host wireless/audio build for redistribution.
    # They are validated above but have no installation or runtime use on HU.
    require(sha(sources['smartphone_integrator.original']) == SI_SHA and
            sha(sources['btstack.original']) == BT_SHA, 'Saved stock originals differ')
    require(sources['smartphone_integrator.hook-host'].read_bytes() ==
            prepare(sources['smartphone_integrator.original'].read_bytes()), 'Prepared SI host differs from reviewed transformation')
    firewall.validate_profiles()
    for name in PFS:
        sources[name] = firewall.CONFIG_DIR / name
    baseline = build / 'car-test-20261004/p5092-airplay-auto'
    video_replacements = ('carplay_video_service', 'carplay_video_decoder', 'wireless_video_decoder')
    for name in video_replacements:
        source = build / 'native-si-video' / name
        arm(source)
        sources[name] = source
    main_presentation = validate_main_presentation(
        sources['carplay_video_service'].read_bytes(),
        sources['wireless_video_decoder'].read_bytes())
    require(b'video_main_refresh' in sources['carplay_video_service'].read_bytes(),
            'Main video recovery service missing')
    require(b'VP omx_input' in sources['wireless_video_decoder'].read_bytes(),
            'Main decoder diagnostics missing')
    for name in video.SERVICE_FILES:
        source = baseline / name
        expected = subprocess.check_output(['cksum'], input=source.read_bytes()).decode().strip()
        require(expected == (baseline / (name + '.cksum')).read_text().strip(), 'Sealed video dependency differs: ' + name)
        sources['dependency.' + name] = source
    bt_host = wireless / 'btstack.hook-host'
    require(bt_host.read_bytes() == prepare_bt(sources['btstack.original'].read_bytes()),
            'Prepared BT callback host differs from reviewed transformation')
    sources['btstack.hook-host'] = bt_host
    single.augment(sources, ROOT)
    require(sources['dsistartup.json'] == video_servicemgr.validate(ROOT / video_servicemgr.REVIEWED),
            'Packaged dsistartup.json is not the reviewed file')
    # The installer only compares the unit's framework with this checksum.
    framework_cksum = (stock_framework.CKSUM + '\n').encode()
    destination = build / 'p5092-native-wireless'
    stage = build / ('native-wireless-stage.' + secrets.token_hex(8))
    stage.mkdir(mode=0o700)
    try:
        source_hashes = {name: sha(source) for name, source in sources.items()}
        for name, source in sources.items():
            shutil.copyfile(source, stage / name)
            require(sha(stage / name) == source_hashes[name], "Source changed during package copy: " + name)
        token = secrets.token_hex(16)
        (stage / 'transaction-token').write_text(token + '\n')
        (stage / single.BUILD_ID).write_text(build_id(token) + '\n')
        single.write_contract(stage, single.factory(ROOT))
        (stage / 'bundle-manifest.json').write_text(json.dumps({
            'status': 'EXPERIMENTAL_READY_FOR_MANUAL_HU_VALIDATION',
            'ownership': 'si-unified-manager-v1',
            'firmware_sha256': SI_SHA,
            'main_video_recovery': 'static-main-bounded-idr-omx-trace-v1',
            'java_main_presentation': 'native-si-legacy-fallback-removed-v1',
            'main_presentation': main_presentation,
            'build_proofs': {name: sha(build / name) for name in proofs},
            'limitations': ['No HU validation', 'Prepared SI PF_W loader mapping is experimental pending HU validation',
                            'Self-contained native SI profile; restore returns the factory state, including stock PF without SSH',
                            'Type102 media uses supervised AAC/QNX output; physical route, audible music and continuity require manual HU validation', 'Legacy type100/101 PCM remains diagnostic discard; PCM telephone input is unsupported; type103 supports buffered AAC stereo; Opus16 clock needs phone validation', 'Ambiguous retired same-type HMI ACK requires a new client proxy'],
            'files': {p.name: sha(p) for p in sorted(stage.iterdir())},
        }, indent=2) + '\n')
        for p in list(stage.iterdir()):
            p.chmod(0o600)
            if p.name.endswith('.cksum'):
                continue  # already a checksum (pc.stock.cksum, uaputl.stock.cksum)
            crc = subprocess.check_output(['cksum'], input=p.read_bytes())
            (stage / (p.name + '.cksum')).write_bytes(crc)
        (stage / 'framework.json.stock.cksum').write_bytes(framework_cksum)
        for name, target, permissions in single.TARGETS:
            (stage / name).chmod(int(permissions, 8))
        (stage / 'install_native_wireless.sh').chmod(0o755)
        (stage / 'SHA256SUMS').write_text(''.join(sha(p) + '  ' + p.name + '\n' for p in sorted(stage.iterdir())))
        if destination.exists():
            require(destination.is_dir() and not destination.is_symlink(), 'Invalid destination')
            shutil.rmtree(destination)
        stage.rename(destination)
    finally:
        if stage.exists():
            shutil.rmtree(stage)
    print('Complete local experimental bundle:', destination)
    print('Ready for manual HU validation; not certified as a working release.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--baseline', type=Path, required=True)
    args = parser.parse_args()
    package(args.baseline)
