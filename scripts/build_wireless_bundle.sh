#!/bin/sh
# Host-only complete experimental bundle, including every post-reboot dependency.
set -eu
cd "${0%/*}/.."
mkdir -p build/wireless-receiver/firmware/etc
cp deploy/wireless/firewall/pf.conf deploy/wireless/firewall/pf.ecm0.conf \
    deploy/wireless/firewall/pf.mlan0.conf deploy/wireless/firewall/pf.ppp0.conf \
    build/wireless-receiver/firmware/etc/
sh scripts/build_bluetooth_handoff_helper.sh
cp build/bluetooth-handoff-helper/bluetooth_handoff_helper build/wireless-receiver/
cp deploy/wireless/handoff/framework.json build/wireless-receiver/handoff-framework.json
sh scripts/build_carplay_audio_service.sh
cp build/carplay-audio-service/carplay_audio_service build/wireless-receiver/
cp build/carplay-audio-service/OPUS-COPYING build/carplay-audio-service/FDK-AAC-NOTICE build/carplay-audio-service/fdk-aac-2.0.3-source.tar.gz build/wireless-receiver/
sh scripts/build_wireless_receiver.sh
sh scripts/build_bt_wireless_support.sh
python3 scripts/prepare_bt_hook_host.py local_logs/wireless-btstack/files/eso/bin/apps/btstack \
    build/wireless-receiver/btstack.hook-host
sh scripts/build_identity_provider.sh
cp build/identity-provider/identity_provider build/wireless-receiver/identity_provider
python3 scripts/prepare_wireless_receiver.py "$@"
python3 scripts/prepare_bt_wifi.py
cp third_party/fdk-aac/sha1.h build/wireless-receiver/WIFI-SHA1-NOTICE
python3 - <<'PY'
from pathlib import Path
import os,sys
sys.path.insert(0,'scripts')
import wireless_video_bundle as video
from bt_bootstrap_bundle import write_images
p=Path('build/wireless-receiver')
video.profile(p, verify_hook=False)
write_images(p, p/'bt_wireless_images.h')
PY
docker run --rm --network none --platform=linux/amd64 \
    -v "$PWD":/src:ro -v "$PWD/build/wireless-receiver":/out \
    qnx65-armv7-toolchain:latest sh -c '
set -eu
export PATH=/opt/qnx650/host/linux/x86/usr/bin:$PATH
export QNX_HOST=/opt/qnx650/host/linux/x86 QNX_TARGET=/opt/qnx650/target/qnx6
cd /src
arm-unknown-nto-qnx6.5.0eabi-gcc -std=c99 -Wall -Wextra -Werror -O2 -fPIC -shared \
    -I/out \
    src/hook_btstack/bt_preload.c src/hook_btstack/bt_phone_events.c src/hook_btstack/bt_phone_lifecycle.c \
    src/hook_btstack/bt_sdp.c src/hook_btstack/bt_rfcomm.c src/hook_btstack/bt_bootstrap_client.c \
    src/hook_btstack/bt_wifi_config.c src/common/crypto/wpa_psk.c \
    src/common/local_peer.c src/common/local_process.c \
    src/common/carplay_bootstrap_paths.c src/common/carplay_bt_bootstrap.c src/common/carplay_bt_channel.c \
    src/common/iap2/iap2_carplay_control.c src/common/iap2/iap2_control_codec.c \
    src/common/carplay_video/receiver_ipc.c \
    src/common/iap2/iap2_identity.c \
    src/common/async_log.c \
    -lsocket -lc -o /out/libbt_wireless.so
'
python3 - <<'PY'
import hashlib,json,os,sys
sys.path.insert(0,"scripts")
import wireless_video_bundle as video
from bt_bootstrap_bundle import validate_unified, UNIFIED_PROFILE, BUILD_SOURCES
from pathlib import Path
p=Path('build/wireless-receiver')
manifest={name:hashlib.sha256((p/name).read_bytes()).hexdigest() for name in
          ('bt_loader_launcher','libbt_wireless.so','wireless_receiver','mfi_sap_helper','info-profile.json','mfi_auth_helper','identity_provider','carplay_audio_service','OPUS-COPYING','FDK-AAC-NOTICE','WIFI-SHA1-NOTICE','pc.stock.cksum','uaputl.stock.cksum','fdk-aac-2.0.3-source.tar.gz')}
manifest['video_profile']=video.profile(p, verify_hook=False)
manifest['bluetooth_handoff']='p5092-native-comm-experimental-v1'
for name in ('bluetooth_handoff_helper','handoff-framework.json'):
    manifest[name]=hashlib.sha256((p/name).read_bytes()).hexdigest()
manifest['sap_lifecycle']='nonblocking-job-control-epoch-v1'
manifest['video_owner_liveness']='nonblocking-close-cooperative-open-v1'
manifest['main_video_recovery']='main-uuid-idr-routing-v1'
manifest['carplay_control']='targeted-dnssd-connect-v1'
manifest['dsicarplay']='p5092-native-active-v1'
manifest['native_si']='p5092-csi1-native-v1'
manifest['native_bt_bootstrap']=UNIFIED_PROFILE
manifest['bt_bootstrap_sources']={name:hashlib.sha256(Path(name).read_bytes()).hexdigest() for name in (
    'src/hook_btstack/bt_bootstrap_client.c','src/hook_btstack/bt_bootstrap_client.h',
    'src/hook_btstack/bt_wireless_runtime.h','src/hook_btstack/bt_rfcomm.c',
    'src/common/carplay_bt_bootstrap.c','src/common/carplay_bt_bootstrap.h',
    'src/common/carplay_bt_channel.c','src/common/carplay_bt_channel.h',
    'src/common/local_peer.c','src/common/local_peer.h',
    'src/common/local_process.c','src/common/local_process.h')}
manifest['native_startup']='si-manager-listener-hmi-start-v1'
manifest['native_device_name']='p5092-bt-remote-name-request-token-v3'
manifest['startup_diagnostics']='bt-tcp-monotonic-v1'
manifest['native_si_disconnect_policy']='enforce-mmi-disconnect-v1'
manifest['bt_phone_lifecycle']='connect-event-thread-v1'
manifest['btstack.hook-host']=hashlib.sha256((p/'btstack.hook-host').read_bytes()).hexdigest()
manifest['mdns_backend']='firmware-dnssd-uap0-v1'
manifest['audio_receive']='service-owned-udp-apap-tcp-v4'
manifest['audio_ipc']='wai13-role-streams-v13'
manifest['siri_duplex']='speech-recognition-opus16-24-48-voice16-v2'
manifest['audio_sink']='qnx-media-service-legacy-pcm-discard-v2'
manifest['connection_diagnostics']='bounded-channel-history-v1'
manifest['audio_socket_contract']='qnx-fcntl-nonnegative-v1'
manifest['audio_prepare_order']='stream-prepare-hmi-ack-driver-prepare-v4'
manifest['audio_hmi_order']='service-prepared-hmi-ack-no-owner-wait-v3'
manifest['audio_buffering']='negotiated-latency-deadline-gap-wait-udp-buffer-v2'
manifest['audio_gap_recovery']='fdk-conceal-retained-decoder-v1'
manifest['audio_decode_errors']='fdk-output-valid-continue-v1'
manifest['audio_timeout_policy']='independent-service-publication-ack-driver-v1'
manifest['audio_pcm_diagnostics']='bounded-playout-write-status-v2'
manifest['audio_pcm_playout']='full-start-capacity-lookahead-refill-underrun-v2'
manifest['audio_hmi_publication']='subscription-confirm-ordinary-updates-v1'
manifest['audio_pcm_fragments']='separate-request-setup-capacity-200ms-v2'
manifest['audio_pcm_plugins']='p5092-disable-mmap-partial-blocks-v1'
manifest['microphone_uplink']='speech-telephony-opus16-24-48-input-rtp-v3'
manifest['microphone_capture']='mic2-dio-hmi-ack-nonblocking-v1'
manifest['opus_version']='1.6.1-portable-fixed-point'
manifest['audio_advertisement']='diplay-roles-buffered-aac23-v2'
manifest['network_iap_application']='bounded-v1'
manifest['wifi_credentials_source']='live_persistence_uap0_psk_verified'
manifest['network_iap_wireless_control']='validated-5703-4301-wifi-before-start-v2'
manifest['iap2_media_remote']='reference-hid-start-after-subscriptions-v1'
manifest['network_iap_send_completion']='event-socket-write-v1'
manifest['application_event_send_completion']='socket-write-v1'
manifest['application_resource_send_completion']='socket-write-v1'
manifest['wireless_ports.h']=hashlib.sha256(Path('src/carplay_manager/wlan/ports.h').read_bytes()).hexdigest()
sources = set(BUILD_SOURCES)
for directory in ('src/hook_btstack', 'src/common/iap2', 'src/common/net'):
    sources.update(str(path) for path in Path(directory).glob('*.[ch]'))
sources.update(('src/common/carplay_bootstrap_paths.c', 'src/common/carplay_bootstrap_paths.h',
                'src/common/async_log.c', 'src/common/async_log.h',
                'src/common/crypto/wpa_psk.c', 'src/common/crypto/wpa_psk.h',
                'third_party/fdk-aac/sha1.c', 'third_party/fdk-aac/sha1.h',
                'src/common/carplay_video/receiver_ipc.c',
                'src/common/carplay_video/receiver_ipc.h'))
manifest['bt_bootstrap_sources'].update({name:hashlib.sha256(Path(name).read_bytes()).hexdigest()
                                        for name in sorted(sources)})
validate_unified(p, manifest)
for name in ('libbt_wireless.so','bt_wireless_config.h','info-profile.json'):(p/name).chmod(0o600)
(p/'bundle-manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
print('Combined bundle built; private configuration embedded, no HU connection.')
PY
