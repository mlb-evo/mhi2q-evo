#!/usr/bin/env python3
"""Combined diagnostic BT/Wi-Fi/network probe using the proven recoverable loader."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import tempfile
import uuid

import btstack_deploy as loader
import wireless_firewall as firewall
import wireless_video_bundle as video_bundle
from analyze_wireless_discovery import analyze as analyze_discovery
from hu_remote import q, read_files

ROOT=Path(__file__).resolve().parents[1]
RECEIVER_LOG='/tmp/bt_wireless_receiver.log'
VIDEO_CAPTURE_FILES = (
    'carplay_video_supervisor.log', 'carplay_video_start.log',
    'carplay_video_service.log', 'carplay_video_service.log.1',
    'carplay_video_probe.log', 'carplay_video_probe.log.1',
    'carplay_java.log', 'carplay_java.log.1', 'carplay_hook.log',
    'carplay_hook.log.1', 'maneuver_render.log',
)


# Current bootstrap excludes RGI; retain readiness recognition for saved legacy captures.
NETWORK_APPLICATION_SUBSCRIPTION_COUNTS = (4, 5)

def validate_handoff_profile(build,manifest):
    handoff=manifest.get('bluetooth_handoff')
    if handoff is not None:
        if handoff != 'p5092-native-comm-experimental-v1':
            raise ValueError('Unsupported Bluetooth handoff profile')
        for name in ('bluetooth_handoff_helper','handoff-framework.json'):
            data=(build/name).read_bytes()
            if hashlib.sha256(data).hexdigest()!=manifest.get(name):
                raise ValueError('Bluetooth handoff dependency mismatch: '+name)
            if data not in (build/'libbt_wireless.so').read_bytes():
                raise ValueError('Bluetooth handoff dependency absent from hook: '+name)
        if (build/'handoff-framework.json').read_bytes()!=(ROOT/'deploy/wireless/handoff/framework.json').read_bytes():
            raise ValueError('Bluetooth handoff configuration differs from reviewed source')


def payloads(folder, build=None):
    build=build or ROOT/'build/wireless-receiver'
    manifest=json.loads((build/'bundle-manifest.json').read_text())
    if manifest.get('native_si'):
        raise ValueError('Native SI requires the complete p5092-native-wireless installer; '
                         'the BT-only installer cannot install this bundle')
    if manifest.get('audio_receive') != 'output-lpcm-100-101-discard-v1' or manifest.get('audio_sink') != 'discard':
        raise ValueError('Rebuild wireless bundle: diagnostic audio profile missing or unsupported')
    if manifest.get('mdns_backend') != 'firmware-dnssd-uap0-v1':
        raise ValueError('Rebuild wireless bundle: firmware DNS-SD backend missing or unsupported')
    if manifest.get('carplay_control') != 'targeted-dnssd-connect-v1':
        raise ValueError('Rebuild wireless bundle: targeted CarPlay Control client missing or unsupported')
    if manifest.get('wireless_ports.h') != firewall.sha(firewall.PORTS.read_bytes()):
        raise ValueError('Rebuild wireless bundle: firewall/receiver port policy mismatch')
    validate_handoff_profile(build,manifest)
    video_profile=video_bundle.validate(build,manifest)
    if video_profile:(folder/"video-profile.json").write_text(json.dumps(video_profile,indent=2)+"\n")
    if manifest.get('network_iap_application')=='bounded-v1':
        helper=(build/'mfi_auth_helper').read_bytes()
        if hashlib.sha256(helper).hexdigest()!=manifest.get('mfi_auth_helper'):
            raise ValueError('Network iAP MFi helper mismatch; rebuild bundle')
    out={}
    for dest,source in [('bt_loader_launcher','bt_loader_launcher'),('libbt_loader_probe.so','libbt_wireless.so')]:
        data=(build/source).read_bytes()
        if hashlib.sha256(data).hexdigest()!=manifest[source] or not 52<=len(data)<=1024*1024 or data[:6]!=b'\x7fELF\1\1' or data[18:20]!=b'\x28\0':
            raise ValueError('Bundle artifact mismatch: '+source)
        (folder/dest).write_bytes(data);out[dest]=data
    identity=(build/'identity.bin').read_bytes()
    if hashlib.sha256(identity).hexdigest()!=manifest['identity.bin']:raise ValueError('Persistent identity mismatch')
    (folder/'receiver-identity.bin').write_bytes(identity)
    (folder/'bundle-manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
    return out,identity


def restored_sessions(target):
    """Load verified candidates; the installer selects by the HU snapshot."""
    candidates=[]
    for path in list((ROOT/'local_logs').glob('bt-loader-probe.*/state.json'))+list((ROOT/'local_logs').glob('wireless-receiver.*/state.json')):
        try:
            state=json.loads(path.read_text())
            if state.get('phase')=='restored' and state.get('target')==target:
                prior,stock,unused,library=loader.session(path.parent)
                candidates.append((prior,stock,library))
        except (OSError,ValueError,KeyError):continue
    return candidates


# The preparation header and final RFCOMM report repeat these provenance fields.
REPEATED_REPORT_METADATA = frozenset(('wireless_ap_address_source',
                                     'wireless_ap_credentials_source',
                                     'wireless_identity_source',
                                     'wireless_identity_name_source'))


def unique_fields(raw):
    fields={}
    counts={}
    for line in raw.decode('utf-8','replace').splitlines():
        if not re.match(r'^[a-z][a-z0-9_]*=',line):continue
        key,value=line.split('=',1)
        counts[key]=counts.get(key,0)+1
        if key in fields:
            if key not in REPEATED_REPORT_METADATA or counts[key]>2 or fields[key]!=value:
                raise ValueError('Duplicate report field: '+key)
        fields[key]=value
    return fields


def progress_records(raw):
    records=[]
    for line in raw.splitlines(keepends=True):
        # A concurrent collection can end halfway through the final write.
        if not line.endswith(b'\n') or not line.startswith(b'progress '):continue
        text=line.decode('ascii','ignore').strip().split()[1:]
        record={}
        for word in text:
            if '=' not in word:break
            key,value=word.split('=',1)
            if key in record:break
            record[key]=value
        else:
            if record.get('v')=='1' and record.get('ms','').isdigit() and re.fullmatch(r'[a-z_]+',record.get('wait','')):
                records.append(record)
    return records


def handoff_records(network):
    # Native stdout can interleave prefixes/NUL padding with async log records.
    # Preserve complete structured handoff fields; never expose native free text.
    return re.findall(r'bluetooth_handoff=[a-z_]+(?: [a-z_]+=[A-Za-z0-9_./:+-]+)*', network)


def summarize(folder,state):
    log=(folder/'loader.log').read_bytes();processes=(folder/'processes.txt').read_bytes()
    verified,unused=loader.summarize_hook_load(log,processes,state)
    raw_sdp=(folder/'sdp.log').read_bytes()
    fields=unique_fields(raw_sdp)
    progress=progress_records(raw_sdp)
    if not verified or fields.get('token')!=state['token']:progress=[]
    latest=next((r for r in reversed(progress) if 'mfi' in r),{})
    network=(folder/'receiver.log').read_text(errors='replace')
    bound=network.splitlines().count('token='+state['token'])==1
    bt_ok=verified and fields.get('token')==state['token'] and fields.get('code_fingerprint')=='matched' and all(
        fields.get(k)==v for k,v in {'auth_identify_accepted':'1','auth_success':'1','auth_failure':'0','auth_stop':'0',
                                   'rf_connected':'1','rf_closed':'1','rf_open_rc':'2','rf_fault':'0','rf_link_error':'0','rf_final_owned':'0','rf_final_state':'0','rf_report_complete':'1',
                                   'wireless_probe':'v1','wireless_authorized':'1','wireless_control_error':'0'}.items())
    close_ok=(fields.get('rf_close_called')=='0' and fields.get('rf_close_rc')=='-1') or fields.get('rf_close_rc')=='2'
    bt_ok=bt_ok and close_ok
    # A generated frame alone is not a completed SDK send.
    sent=[key[:-5] for key,value in fields.items() if re.fullmatch(r'rf_tx[0-9]+_sent',key) and value=='1']
    bt_ok=bt_ok and bool(sent) and all(fields.get(key+'_done')=='1' and fields.get(key+'_rc')=='2' for key in sent)
    # These are implementation-generated counts, not independent packet capture.
    def number(key):
        value=fields.get(key,'');return int(value) if value.isdigit() else 0
    wifi=number('wireless_wifi_pre')+number('wireless_wifi_post');start=number('wireless_starts')
    pairing=bound and 'pair_verify=accepted control_encryption=enabled' in network
    setup=bound and 'setup_session=accepted' in network
    data=bound and 'type130_connected=1' in network
    app_ready=bound and any(
        ('network_iap_app identified=1 authenticated=1 subscriptions=%d ready=1' % count) in network
        for count in NETWORK_APPLICATION_SUBSCRIPTION_COUNTS)
    duplex=app_ready
    protocol_failure=bound and any(line.startswith(('event_iap_response=rejected ', 'network_iap_error=', 'type130_read_failed ')) for line in network.splitlines())
    ok=bt_ok and wifi>0 and start==1 and pairing and setup and data and duplex and not protocol_failure
    lines=['NETWORK_CHECK_COMPLETE' if ok else 'INCOMPLETE',
           'Bluetooth Identification/MFi: '+('accepted' if bt_ok else 'not fully confirmed'),
           f'Wi-Fi response frames generated: {wifi}; start-session frames generated: {start}.',
           f'Network pair-verify: {int(pairing)}; session SETUP: {int(setup)}; type130 connection: {int(data)}; bidirectional iAP2 handshake: {int(duplex)}.',
           'Network MFi SAP response: '+('sent; inspect subsequent progress' if bound and 'network_mfi=responded' in network else 'not observed'),
           'Network iAP2 application: '+('accepted identity/auth and subscriptions' if app_ready else 'not fully confirmed; link handshake alone is insufficient'),
           'Stock SI/media integration is not implemented. No CarPlay image/audio success claim.',
           'Audio diagnostic sink: discard. SETUP readiness, packet authentication and PCM delivery do not confirm playback.',
           'Restore this loader session, then restart MMI. Pairing identity/store remain in /mnt/persist.']
    if verified and fields.get('token')==state['token'] and fields.get('wireless_receiver_prepared')=='0':
        lines.insert(1,'Stopped before SDP/RFCOMM: receiver preparation failed; Bluetooth authentication was not attempted.')
        for key in ('wireless_backend_error','wireless_file_path','wireless_file_operation','wireless_file_errno','wireless_file_written'):
            if key in fields:lines.append(key+'='+fields[key])
    if verified and fields.get('token')==state['token']:
        for key in ('wireless_ap_address_source','wireless_ap_credentials_source'):
            if key in fields:lines.append(key+'='+fields[key])
        lines.insert(1,'MFi acceptance observed: '+fields.get('auth_success',latest.get('mfi','unknown (report absent)'))+'; Identification acceptance: '+fields.get('auth_identify_accepted',latest.get('identified','unknown (report absent)'))+'.')
        if fields.get('auth_failure')=='7427':
            tags=[fields[k] for k in sorted(fields) if re.fullmatch(r'auth_reject_tag[0-9]+',k)]
            lines.insert(2,'iPhone rejected Identification (0x1d03); rejected parameter IDs: '+(', '.join(tags) if tags else 'not retained in this capture')+'.')
    if verified and fields.get('token')==state['token'] and fields.get('rfcomm_delegated')=='1' and fields.get('rf_report_complete')!='1':
        lines.insert(1,'RFCOMM final report absent: exchange may still be running; missing auth counters do not mean not attempted.')
        lines=[('Intermediate capture: collect again to observe progress; a snapshot is not proof that the worker is still advancing. No reinstall required.' if line.startswith('Restore this loader session,') else line) for line in lines]
    if progress:
        current=progress[-1]
        lines.insert(1,'Live snapshot at '+current['ms']+' ms after RFCOMM preparation; waiting: '+current['wait']+'.')
        if latest:
            lines.append('Live Bluetooth address vs /info.bluetoothIDs: '+{'1':'matched','2':'MISMATCH'}.get(latest.get('info_bt_match'),'not confirmed')+'.')
            for name,label in (('carplay','0x4300 wireless CarPlay availability'),('wireless','0x4e0d wireless transport availability')):
                seen=latest.get(name+'_seen')
                value=latest.get(name+'_available')
                observed=('available' if value=='1' else 'unavailable') if seen=='1' and value in ('0','1') else ('not observed' if seen=='0' else 'not recorded by this bundle')
                lines.append('Bluetooth '+label+': '+observed+'. This is separate from iPhone menu presentation.')
            lines.insert(2,'Observed RFCOMM connected='+latest.get('connected','?')+'; MFi='+latest.get('mfi','?')+'; Identification='+latest.get('identified','?')+'; failure='+latest.get('failure','?')+'; stop='+latest.get('stop','?')+'; fault='+latest.get('fault','?')+'.')
            if latest.get('failure')=='7427':lines.insert(3,'Identification rejection parameter IDs: '+latest.get('rejects','unknown')+'.')
            if fields.get('rf_report_complete')!='1':
                lines=[('Observed generated Wi-Fi frames: '+latest.get('wifi','?')+'; start frames: '+latest.get('starts','?')+' (intermediate; final send completion unconfirmed).' if line.startswith('Wi-Fi response frames generated:') else line) for line in lines]
    net_path=folder/'network.log'
    if net_path.exists():
        net=net_path.read_text(errors='replace')
        if net.splitlines().count('token='+state['token'])==1:
            samples=sum(line.startswith('sample_done=') for line in net.splitlines())
            ended='network_observer_end ' in net
            lines.append(f'AP evidence: {samples} completed sampling rounds; observer finished={int(ended)}. Inspect private network.log; stations/leases are not phone identity proof.')
        else:lines.append('AP evidence missing or session token mismatch.')
    else:lines.append('AP observer evidence absent (older bundle or collection).')
    if bound:
        lines.extend(handoff_records(network))
        diagnostics=[line for line in network.splitlines() if line.startswith(('receiver_failure ', 'event_iap_response=rejected ', 'channel_io ', 'type130_read_failed '))]
        lines.extend(diagnostics[-12:])
        connection=[line for line in network.splitlines() if line.startswith((
            'connection_failure ', 'connection_channel ', 'connection_recent ',
            'connection_audio ', 'connection_video '))]
        lines.extend(connection[-64:])
        lines.extend(line for line in network.splitlines() if line.startswith((
            'receiver_lifetime ', 'receiver_exit ', 'control_establish_timeout ',
            'video_command_', 'video_service_end ', 'teardown ', 'peer_teardown ',
            'event_cseq_exhausted=', 'mdns_failure ', 'mdns_recovered ')))
        lines.extend(line for line in network.splitlines() if 'async-log ' in line)
        lines.extend(line for line in network.splitlines() if line.startswith(('video_listener=', 'video_connected=', 'video_end ', 'wireless-main-display=', 'wireless-cluster-decode-only=', 'VP decoded=', 'VP STOP ', 'network_iap_application=', 'network_iap_mode=', 'network_iap_app ', 'network_iap_error=', 'network_iap_helper ', 'network_iap_end ')))
        lines.extend(line for line in network.splitlines() if line.startswith(('carplay_control=', 'mdns_advertising=', 'mdns_daemon=', 'mdns_registration=',
                                                                       'mdns_runtime=', 'mdns_library=', 'mdns_initialization=',
                                                                       'network_evidence ')))
        lines.extend(line for line in network.splitlines() if line.startswith(('dsicarplay=', 'audio_helper ', 'audio_helper_start ', 'audio_socket_prepared ', 'audio_pcm_', 'audio_hmi ', 'audio_setup_prepared ', 'audio_setup_completion ', 'audio_resource_failure ', 'audio_state ', 'audio_cleanup ', 'audio_setup_accepted ', 'audio_setup ', 'audio_setup_field ', 'audio_setup_kind=', 'audio_format_candidate=', 'audio_setup_rejected=', 'info_mac_address=','record_control=','setup_stream_type=','setup_peer_features=','setup_peer_options ','setup_enabled_features=','session_plist ','session_array ','session_number ','session_feature ','session_feature_other ','session_transport ','info_profile ','info_array ','pair_setup=','pairing_store=')))
        pairing_events=[line for line in network.splitlines()
                        if line.startswith(('pair_setup=','pairing_store=','pair_verify=accepted'))]
        if pairing_events and pairing_events[-1]=='pair_setup=rejected_stored_peer_mismatch':
            lines.insert(1,'BLOCKER: authenticated pair-setup identity/key differs from the saved peer; saved pairing was retained. Waiting will not reconcile these keys; an explicit re-pair procedure is required.')
            lines=[('Preserve this capture; restore this loader session, then restart MMI. Do not delete the saved pairing identity/store automatically.'
                    if line.startswith('Intermediate capture:') else line) for line in lines]
        responses=[line for line in network.splitlines() if line.startswith('response_queued ')]
        if responses:lines.append('Last receiver response (queued, delivery unconfirmed): '+responses[-1])
        if 'stop=stock_media_adapter_not_implemented' in network:
            lines.insert(1,'BLOCKER: iPhone requested a media stream which this receiver does not implement. Control RECORD acceptance is not media readiness.')
            lines=[('Restore this loader session, then restart MMI. Pairing identity/store remain in /mnt/persist.'
                    if line.startswith('Intermediate capture:') else line) for line in lines]
    if bound and any(line.startswith('receiver_end ') for line in network.splitlines()):
        teardown=any(line.startswith('request_channel=control method=TEARDOWN ') for line in network.splitlines())
        retained=any(line.startswith('peer_teardown ') for line in network.splitlines())
        lines.append('Receiver has finished; further waiting cannot advance this receiver run. Inspect receiver_exit/stop for the cause.')
        if teardown:
            lines.append('Peer TEARDOWN was also observed; '+('bounded request body retained in private receiver.log.' if retained else 'request body/reason is not retained in this log.'))
        lines=[('Restore this loader session, then restart MMI. Pairing identity/store remain in /mnt/persist.'
                if line.startswith('Intermediate capture:') else line) for line in lines]
    if bound:lines.extend(x for x in network.splitlines() if x.startswith('info_mac_selection '))
    stops=[x for x in network.splitlines() if x.startswith(('stop=','info_mac_failure ','file_failure ','network_mfi_helper=','receiver_end'))]
    if stops:lines+=stops[-6:]
    if bound and 'record_requested=1 media_backend=absent' in network:
        lines.insert(1,'BLOCKER: receiver rejects RECORD with 461 because its media backend is absent. Repeating collect does not change this implementation boundary.')
        lines=[('Restore this loader session, then restart MMI. Pairing identity/store remain in /mnt/persist.'
                if line.startswith('Intermediate capture:') else line) for line in lines]
    pf_path=folder/'firewall.log'
    if pf_path.exists():
        pf_text=pf_path.read_text(errors='replace')
        match=re.search(r'=== pfctl -sr ===\n(.*?)\nquery_exit=0(?:\n|$)',pf_text,re.S)
        if match and 'block drop in quick on uap0 from any to (uap0)' in match[1]:
            expected=firewall.ports()
            if not any(re.search(r'\b'+str(port)+r'\b',match[1]) for port in expected.values()):
                lines.insert(1,'BLOCKER: diagnostic listener allowances are absent from the active PF rule snapshot; uap0 quick block remains. Waiting for Bluetooth completion will not fix this ruleset.')
    lines.append(stock_process_summary(folder,state['token']))
    return ok,'\n'.join(lines)+'\n'


STOCK_PROCESSES = ('dio_manager', 'smartphone_integrator', 'bluetooth', 'btstack')


def stock_process_command(token):
    # One pidin invocation, no full argv or extra SSH; a failed query is not absence.
    return ("stock_rc=0; stock_rows=$(pidin ar 2>/dev/null) || stock_rc=$?; "
            "echo token=" + q(token) + "; "
            'echo "$stock_rows" | while read stock_pid stock_exe stock_rest; do '
            'case "$stock_pid" in ""|*[!0-9]*) continue;; esac; '
            'stock_name=${stock_exe##*/}; case "$stock_name" in '
            'dio_manager|smartphone_integrator|bluetooth|btstack) '
            'echo "process=$stock_name pid=$stock_pid";; esac; done; '
            'echo "stock_process_exit=$stock_rc"')


def stock_process_summary(folder, token):
    path = folder / 'stock-processes.txt'
    unknown = 'Stock process snapshot: unknown (missing, failed or mismatched capture).'
    if not path.is_file():
        return unknown
    rows = path.read_text(errors='replace').splitlines()
    if rows.count('token=' + token) != 1 or rows.count('stock_process_exit=0') != 1:
        return unknown
    counts = dict.fromkeys(STOCK_PROCESSES, 0)
    seen = set()
    for row in rows:
        if row in ('', 'token=' + token, 'stock_process_exit=0'):
            continue
        match = re.fullmatch(r'process=(dio_manager|smartphone_integrator|bluetooth|btstack) pid=([0-9]+)', row)
        if not match or int(match[2]) == 0 or match[2] in seen:
            return unknown
        seen.add(match[2]); counts[match[1]] += 1
    result = 'Stock process snapshot: ' + ', '.join(name + '=' + str(counts[name]) for name in STOCK_PROCESSES) + '.'
    if counts['dio_manager'] == 0:
        result += ' No DIO process observed at collection time; a live stock handoff owner is not available in this snapshot.'
    else:
        result += ' DIO presence does not prove a live Bluetooth proxy or ownership of this wireless session.'
    return result


def firewall_snapshot_command():
    # Read-only; each native query is bounded, no pfctl load/flush/disable.
    return r"""(
PATH=/mnt/app/armle/usr/sbin:/mnt/app/armle/sbin:/mnt/app/armle/usr/bin:/usr/sbin:/usr/bin:/bin:/sbin:$PATH
export PATH
query() {
    echo "=== $* ==="
    if ! command -v "$1" >/dev/null 2>&1; then echo unavailable; return; fi
    "$@" 2>&1 &
    child=$!
    (sleep 2; kill -KILL "$child" 2>/dev/null) </dev/null >/dev/null 2>&1 &
    timer=$!
    rc=0
    wait "$child" || rc=$?
    echo "query_exit=$rc"
    kill "$timer" 2>/dev/null || :
    wait "$timer" 2>/dev/null || :
}
query pfctl -si
query pfctl -sr
query pfctl -a '*' -sr
query netstat -an
for config in /etc/pf.conf /etc/pf.ecm0.conf /etc/pf.mlan0.conf /etc/pf.ppp0.conf /net/mmx/mnt/system/etc/pf.conf /net/mmx/mnt/system/etc/pf.ecm0.conf /net/mmx/mnt/system/etc/pf.mlan0.conf /net/mmx/mnt/system/etc/pf.ppp0.conf; do
    echo "=== config $config ==="
    if [ -f "$config" ] && [ ! -L "$config" ]; then cat "$config"; else echo unavailable_or_symlink; fi
done
)"""


def displaymanager_snapshot_command(mode):
    if mode not in ('gd', 'gs'):
        raise ValueError('Read-only DisplayManager mode required')
    helper = q('/mnt/app/root/hooks/dmdt_capture')
    return ('dmdt_rc=0; if [ -x {0} ] && [ ! -L {0} ]; then '
            'IPL_CONFIG_DIR=/etc/eso/production {0} {1} 2>&1 || dmdt_rc=$?; '
            'else echo "dmdt_capture unavailable"; dmdt_rc=127; fi; '
            'echo "dmdt_capture_exit=$dmdt_rc"').format(helper, mode)


def collect(remote,folder,state):
    separator='WCP_CAPTURE_'+uuid.uuid4().hex
    commands=[]
    names=['loader.log','launcher.log','sdp.log','receiver.log','network.log','discovery.status','discovery.pcap']
    for path in [loader.LOG,loader.LAUNCH_LOG,'/tmp/bt_sdp_probe.log',RECEIVER_LOG,'/tmp/bt_wireless_network.log','/tmp/bt_wireless_discovery.status','/tmp/bt_wireless_discovery.pcap']:
        commands.append('if [ -f %s ] && [ ! -L %s ]; then cat %s; fi'%(q(path),q(path),q(path)))
    commands.append(firewall_snapshot_command());names.append('firewall.log')
    commands.append(loader.process_command());names.append('processes.txt')
    commands.append(stock_process_command(state['token']));names.append('stock-processes.txt')
    for name in VIDEO_CAPTURE_FILES:
        path = '/tmp/' + name
        commands.append('if [ -f %s ] && [ ! -L %s ]; then cat %s; fi' % (q(path), q(path), q(path)))
        names.append(name)
    for mode in ('gd', 'gs'):
        commands.append(displaymanager_snapshot_command(mode))
        names.append('displaymanager-' + mode + '.log')
    raw=remote.run(('\necho\necho %s\n'%q(separator)).join(commands),read_only=True)
    if (folder/'wireless-capture.txt').exists():
        archive=Path(tempfile.mkdtemp(prefix='capture-history.',dir=folder));archive.chmod(0o700)
        for name in names+['wireless-capture.txt','SUMMARY.txt','discovery-analysis.json']:
            if (folder/name).is_file():shutil.copy2(folder/name,archive/name)
    (folder/'wireless-capture.txt').write_bytes(raw)
    parts=raw.split(('\n'+separator+'\n').encode())
    if len(parts)!=len(names):raise ValueError('Malformed capture; raw output preserved')
    for name,data in zip(names,parts):(folder/name).write_bytes(data)
    discovery=analyze_discovery(folder)
    print('Discovery: decoded DNS datagrams=%d; PCAP records=%s; decode/availability warnings=%d (private discovery-analysis.json).' % (len(discovery['mdns']),discovery.get('pcap_records','incomplete'),len(discovery['errors'])))
    ok,summary=summarize(folder,state);(folder/'SUMMARY.txt').write_text(summary);print(summary)
    print('Сбор: '+str(folder));return ok


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('mode',choices=['recover','collect','restore'])
    p.add_argument('--target',default='mmi');p.add_argument('--session',type=Path)
    p.add_argument('--reuse-restored-session',type=Path)
    p.add_argument('--auto-session',action='store_true')
    p.add_argument('--bundle-dir',type=Path,default=ROOT/'build/wireless-receiver',
                   help='Local complete installed bundle for recovery; collect/restore use the saved session')
    a=p.parse_args();folder=a.session
    try:
        if a.auto_session:
            if folder or a.mode not in ('collect','restore'):p.error('--auto-session is only for collect/restore without --session')
            candidates=[]
            for path in (ROOT/'local_logs').glob('wireless-receiver.*/state.json'):
                state=json.loads(path.read_text())
                if state.get('phase')!='restored':candidates.append(path.parent)
            if len(candidates)!=1:raise ValueError('Expected exactly one unfinished wireless session; use --session')
            folder=candidates[0]
        if a.mode in ('install','recover'):
            if folder:p.error(a.mode+' creates a new session')
            folder=Path(tempfile.mkdtemp(prefix='wireless-receiver.',dir=ROOT/'local_logs'));folder.chmod(0o700)
            print(('Папка восстановления: ' if a.mode=='recover' else 'Папка попытки установки: ')+str(folder),flush=True)
            files,identity=payloads(folder,a.bundle_dir)
            print('Локальный пакет: '+str(a.bundle_dir.resolve()),flush=True)
            profile_path=folder/'video-profile.json'
            if profile_path.exists() and json.loads(profile_path.read_text())['mode']=='service-main-only-v1':
                print('Тест main110-only: receiver включает только основной поток; '
                      'decoder111 и изображение CarPlay на приборке в этой попытке не запускаются.',flush=True)
            remote=loader.LoggedRemote(a.target,folder)
            if a.mode=='recover':
                loader.recover_session(remote,folder,files)
                print('Локальная сессия восстановлена. Файлы MMI не изменены. Команды:')
                for mode in ('collect','restore'):
                    print('python3 scripts/wireless_receiver_probe.py '+mode+' --session '+str(folder))
                return 0
            print('MMI включена; USB отключён, звонка нет. Подключён только нужный iPhone по Bluetooth. '
                  'Wi-Fi и Bluetooth на iPhone включены; штатная точка доступа MMI включена. '
                  'IP берётся из живого uap0; SSID, пароль и канал пока из приватной конфигурации. '
                  'Текущие настройки AP дополнительно читаются в приватный network.log.',flush=True)
            print('После успешной установки: штатно перезапустите MMI, разблокируйте iPhone, '
                  'подтвердите CarPlay, если появится запрос. Не отключайте Bluetooth/Wi-Fi. Первый collect можно выполнить через 20–30 секунд; повторный покажет прогресс. '
                  'Один запуск проверит BT/MFi, выдачу Wi-Fi, pairing и сеть; вывод видео зависит от отдельно установленной сборки carplay_video_service.',flush=True)
            identity_path = '/mnt/persist/wcp-receiver.identity'
            video_enabled = (folder / 'video-profile.json').exists()
            sources = read_files(remote, [identity_path], optional=(identity_path,),
                                 prefix=video_bundle.preflight_command() if video_enabled else '')
            if sources[identity_path] not in (None, identity):
                raise ValueError('HU has a different receiver identity; refusing overwrite')
            reuse=None;reuse_candidates=None
            if a.reuse_restored_session:
                prior,stock,unused,library=loader.session(a.reuse_restored_session);reuse=(prior,stock,library)
            else:reuse_candidates=restored_sessions(a.target)
            if (folder/'video-profile.json').exists():
                print('Видео SETUP передаётся отдельному carplay_video_service: основной поток использует графический профиль ID59; вывод приборки требует HU/Java-интеграции.',flush=True)
            firewall.prepare(remote,folder)
            loader.install(remote,folder,files,reuse,reuse_candidates=reuse_candidates)
            print('Установлено и проверено. Перезапустите MMI; после теста:')
            print('python3 scripts/wireless_receiver_probe.py collect --session '+str(folder))
        else:
            if not folder:p.error('--session required')
            state,original,launcher,library=loader.session(folder)
            if state.get('probe_kind')!='wireless-check':raise ValueError('Not a combined wireless session')
            remote=loader.LoggedRemote(state['target'],folder)
            if a.mode=='restore':
                loader.restore(remote,folder,state,original,launcher)
                print('Штатный btstack восстановлен. Перезапустите MMI. Постоянные ключи pairing сохранены.')
            else:
                if state.get('phase')=='restored':raise ValueError('Session already restored; previous capture preserved')
                print('После штатного перезапуска collect доступен сразу: текущие этапы и причина ожидания читаются одним SSH; '
                      'повторных подключений и запросов телефону нет.',flush=True)
                print('Для сбора настроек AP: штатная точка MMI включена; iPhone подключён по Bluetooth, '
                      'USB отключён, Wi-Fi включён. Первый сбор через 2 минуты после загрузки MMI. '
                      'network.log может содержать пароль AP — присылайте путь к папке, а не содержимое лога.',flush=True)
                if not collect(remote,folder,state):return 1
    except (OSError,ValueError,RuntimeError,KeyError) as exc:
        print('STOP: '+str(exc))
        if folder and folder.is_dir():
            if a.mode in ('install','recover'):(folder/(a.mode+'-error.txt')).write_text(str(exc)+'\n')
            if (folder/'state.json').exists():print('Восстановление: python3 scripts/wireless_receiver_probe.py restore --session '+str(folder))
            else:print(('Восстановление сессии не создало' if a.mode=='recover' else 'Установка не создала')+' state.json; collect/restore для этой папки неприменимы.')
        return 1
    return 0

if __name__=='__main__':
    os.umask(0o077);raise SystemExit(main())
