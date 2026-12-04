import importlib.util
import json
import os
import subprocess
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'scripts'))
import wireless_receiver_probe as probe

class ProbeTest(unittest.TestCase):
    def test_bt_only_installer_rejects_native_si_profile(self):
        build = self.root / 'native-build'
        build.mkdir()
        (build / 'bundle-manifest.json').write_text(json.dumps({'native_si': 'p5092-csi1-native-v1'}))
        with self.assertRaisesRegex(ValueError, 'complete p5092-native-wireless installer'):
            probe.payloads(self.root, build)

    def test_bundle_rejects_retired_mdns_backend(self):
        build = self.root/'build'
        build.mkdir()
        output = self.root/'output'
        output.mkdir()
        for backend in (None, 'custom-multicast'):
            manifest = {'audio_receive': 'output-lpcm-100-101-discard-v1',
                        'audio_sink': 'discard', 'mdns_backend': backend}
            (build/'bundle-manifest.json').write_text(json.dumps(manifest))
            with self.assertRaisesRegex(ValueError, 'firmware DNS-SD backend'):
                probe.payloads(output, build)

    def test_displaymanager_failure_does_not_abort_following_capture(self):
        helper = self.root/'fake-dmdt'
        helper.write_text('#!/bin/sh\n'
                          'test "$IPL_CONFIG_DIR" = /etc/eso/production || exit 99\n'
                          'echo partial-dmdt\nexit 134\n')
        helper.chmod(0o700)
        for mode in ('gd', 'gs'):
            command = probe.displaymanager_snapshot_command(mode).replace(
                probe.q('/mnt/app/root/hooks/dmdt_capture'), probe.q(str(helper)))
            result = subprocess.run(['sh', '-c', 'set -eu\n' + command + '\necho AFTER_CAPTURE'],
                                    capture_output=True, check=True)
            self.assertIn(b'partial-dmdt\ndmdt_capture_exit=134\nAFTER_CAPTURE\n', result.stdout)
            for unavailable in ('printf', 'dirname', 'cksum', 'cmp', 'mkdir'):
                self.assertNotIn(unavailable, command)
        with self.assertRaises(ValueError):
            probe.displaymanager_snapshot_command('set-context')

    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.addCleanup(self.temp.cleanup);self.root=Path(self.temp.name)
        self.state={'token':'a'*32}
        for name in ['loader.log','processes.txt']:(self.root/name).write_bytes(b'fixture')
        self.bt={'token':'a'*32,'code_fingerprint':'matched','auth_identify_accepted':'1','auth_success':'1','auth_failure':'0','auth_stop':'0','rf_connected':'1','rf_closed':'1','rf_open_rc':'2','rf_close_rc':'2','rf_fault':'0','rf_link_error':'0','rf_final_owned':'0','rf_final_state':'0','rf_report_complete':'1','wireless_probe':'v1','wireless_authorized':'1','wireless_control_error':'0','wireless_wifi_pre':'1','wireless_starts':'1','rf_tx0_sent':'1','rf_tx0_done':'1','rf_tx0_rc':'2'}
        self.net='token='+self.state['token']+'\npair_verify=accepted control_encryption=enabled\nsetup_session=accepted\ntype130_connected=1\nnetwork_iap_mode=application_v1\nnetwork_iap_app identified=1 authenticated=1 subscriptions=4 ready=1\n'
    def result(self):
        (self.root/'sdp.log').write_text(''.join(k+'='+v+'\n' for k,v in self.bt.items()))
        (self.root/'receiver.log').write_text(self.net)
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            return probe.summarize(self.root,self.state)[0]
    def test_audio_summary_keeps_distinct_receive_delivery_and_cleanup(self):
        self.net += ('audio_setup_accepted type=100 audio_sink=discard listener=ready\n'
                     'audio_socket_prepared type=102 get_flags=1 set_nonblock=7 set_cloexec=7\n'
                     'audio_helper_start failed=1 operation=ipc_send_buffer errno=22\n'
                     'audio_pcm_params_failed route=mpl5_dio_ent result=-2 call_errno=0 why_failed=0 why=unspecified_or_unknown\n'
                     'audio_state type=100 audio_sink=discard authenticated_packets=2 pcm_delivered=1 driver_bytes=0\n'
                     'audio_cleanup type=100 result=complete errno=0 keys=cleared pcm=cleared\n')
        self.assertTrue(self.result())
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary=probe.summarize(self.root,self.state)[1]
        for line in self.net.splitlines()[-5:]:
            self.assertIn(line, summary)
        self.assertIn('do not confirm playback', summary)

    def test_connection_diagnostics_are_bounded_and_session_bound(self):
        records = [f'connection_recent channel=control index={i}' for i in range(70)]
        self.net += '\n'.join(records) + '\n'
        self.assertTrue(self.result())
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary = probe.summarize(self.root,self.state)[1]
        self.assertNotIn(records[0] + '\n', summary)
        self.assertIn(records[-1], summary)
        (self.root/'receiver.log').write_text(self.net.replace(self.state['token'], 'unbound'))
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary = probe.summarize(self.root,self.state)[1]
        self.assertNotIn(records[-1], summary)

    def test_dsicarplay_diagnostics_are_in_bound_summary(self):
        events = ('dsicarplay=service_registered', 'dsicarplay=command_sent rpc=postButtonEvent cseq=2000001',
                  'dsicarplay=command_written rpc=postButtonEvent cseq=2000001', 'dsicarplay=response_timeout cseq=2000001')
        self.net += '\n'.join(events) + '\n'
        self.assertTrue(self.result())
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary = probe.summarize(self.root,self.state)[1]
        for event in events:
            self.assertIn(event, summary)
        (self.root/'receiver.log').write_text(self.net.replace(self.state['token'], 'unbound'))
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary = probe.summarize(self.root,self.state)[1]
        self.assertNotIn(events[0], summary)

    def test_handoff_stages_are_in_the_bound_summary(self):
        dispatch='bluetooth_handoff=dispatch mode=2 result=0 profile_disconnect_confirmed=0'
        self.net+=dispatch+'\n'
        self.result()
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            self.assertIn(dispatch,probe.summarize(self.root,self.state)[1])
        self.net=self.net.replace('token='+self.state['token'],'token='+'b'*32)
        self.result()
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            self.assertNotIn(dispatch,probe.summarize(self.root,self.state)[1])

    def test_interleaved_handoff_result_is_preserved(self):
        records = ['bluetooth_handoff=agent_start_result result=0 errno_after=0',
                   'bluetooth_handoff=failed reason=agent_start_false errno_after=0',
                   'bluetooth_handoff=child_exit code=1 signal=0']
        self.net += 'Abort was calledT' + records[0] + '\n' + '\0' * 256 + 'd' + records[1] + '\nnamme' + records[2] + '\n'
        self.result()
        with patch.object(probe.loader, 'summarize_hook_load', return_value=(True, '')):
            summary = probe.summarize(self.root, self.state)[1]
            for record in records:
                self.assertIn(record, summary)
            self.assertNotIn('Abort was called', summary)
            self.assertNotIn('\0', summary)
        self.net = self.net.replace('token=' + self.state['token'], 'token=' + 'b' * 32)
        self.result()
        with patch.object(probe.loader, 'summarize_hook_load', return_value=(True, '')):
            self.assertNotIn(records[0], probe.summarize(self.root, self.state)[1])

    def test_install_rejects_old_audio_profile_before_mutation(self):
        build=self.root/'build/wireless-receiver'
        build.mkdir(parents=True)
        (build/'bundle-manifest.json').write_text('{}')
        with patch.object(probe, 'ROOT', self.root):
            with self.assertRaisesRegex(ValueError, 'diagnostic audio profile'):
                probe.payloads(self.root)

    def test_handoff_dependencies_are_verified_before_installation(self):
        import hashlib
        build=self.root/'handoff-bundle';build.mkdir()
        helper=b'ARM_HELPER_FIXTURE'
        config=(probe.ROOT/'deploy/wireless/handoff/framework.json').read_bytes()
        (build/'bluetooth_handoff_helper').write_bytes(helper)
        (build/'handoff-framework.json').write_bytes(config)
        (build/'libbt_wireless.so').write_bytes(b'HOOK'+helper+config)
        manifest={'bluetooth_handoff':'p5092-native-comm-experimental-v1',
                  'bluetooth_handoff_helper':hashlib.sha256(helper).hexdigest(),
                  'handoff-framework.json':hashlib.sha256(config).hexdigest()}
        probe.validate_handoff_profile(build,manifest)
        (build/'bluetooth_handoff_helper').write_bytes(helper+b'tampered')
        with self.assertRaisesRegex(ValueError,'dependency mismatch'):
            probe.validate_handoff_profile(build,manifest)
        (build/'bluetooth_handoff_helper').write_bytes(helper)
        (build/'libbt_wireless.so').write_bytes(b'HOOK'+config)
        with self.assertRaisesRegex(ValueError,'absent from hook'):
            probe.validate_handoff_profile(build,manifest)
        changed=config+b' '
        (build/'handoff-framework.json').write_bytes(changed)
        (build/'libbt_wireless.so').write_bytes(b'HOOK'+helper+changed)
        manifest['handoff-framework.json']=hashlib.sha256(changed).hexdigest()
        with self.assertRaisesRegex(ValueError,'differs from reviewed source'):
            probe.validate_handoff_profile(build,manifest)
        manifest['bluetooth_handoff']='unknown'
        with self.assertRaisesRegex(ValueError,'Unsupported Bluetooth handoff'):
            probe.validate_handoff_profile(build,manifest)

    def test_restored_candidates_are_verified_and_not_selected_by_mtime(self):
        logs=self.root/'local_logs';logs.mkdir()
        valid=[]
        for name,phase,target in [('wireless-receiver.old','restored','fixture'),
                                  ('wireless-receiver.current','restored','fixture'),
                                  ('bt-loader-probe.old','restored','fixture'),
                                  ('wireless-receiver.running','installed','fixture'),
                                  ('wireless-receiver.foreign','restored','other'),
                                  ('wireless-receiver.corrupt','restored','fixture')]:
            folder=logs/name;folder.mkdir()
            state={'phase':phase,'target':target,'token':name}
            (folder/'state.json').write_text(json.dumps(state))
            if phase=='restored' and target=='fixture' and not name.endswith('corrupt'):
                valid.append((state,b'stock',name.encode()))
        os.utime(logs/'wireless-receiver.old/state.json',(2000000000,2000000000))
        def session(folder):
            if folder.name.endswith('corrupt'):raise ValueError('Session file integrity failed')
            state=json.loads((folder/'state.json').read_text())
            return state,b'stock',b'launcher',folder.name.encode()
        with patch.object(probe,'ROOT',self.root),patch.object(probe.loader,'session',side_effect=session) as read:
            candidates=probe.restored_sessions('fixture')
        self.assertCountEqual(candidates,valid)
        self.assertEqual(read.call_count,4)

    def test_complete_boundary(self):self.assertTrue(self.result())
    def test_application_readiness(self):
        self.net=self.net.split('network_iap_app ')[0]
        self.assertFalse(self.result())
        self.net+='network_iap_app identified=1 authenticated=1 subscriptions=4 ready=1\n'
        self.assertTrue(self.result())
        self.net=self.net.replace('subscriptions=4', 'subscriptions=5')
        self.assertTrue(self.result())  # Saved legacy captures remain readable.
        self.net=self.net.replace('subscriptions=5', 'subscriptions=3')
        self.assertFalse(self.result())
    def test_application_link_only_insufficient(self):
        self.net=self.net.split('network_iap_mode=')[0]+'network_iap detected=1 syn=1 ack=1 error=0\n'+'event_iap_response=accepted\n'*3
        self.assertFalse(self.result())
    def test_stale_network(self):self.net=self.net.replace('a'*32,'b'*32);self.assertFalse(self.result())
    def test_duplicate_token(self):self.net+='token='+self.state['token']+'\n';self.assertFalse(self.result())
    def test_missing_authentication(self):self.net=self.net.replace('authenticated=1','authenticated=0');self.assertFalse(self.result())
    def test_unsent_completion(self):self.bt['rf_tx0_done']='0';self.assertFalse(self.result())
    def test_trace_lines_not_fields(self):self.assertEqual(probe.unique_fields(b'rf_trace 12 kind=1 status=0\nrf_trace 12 kind=2 status=0\na=1\n'),{'a':'1'})
    def test_matching_preparation_and_final_metadata(self):
        for key in probe.REPEATED_REPORT_METADATA:
            raw=(key+'=source\n'+key+'=source\n').encode()
            self.assertEqual(probe.unique_fields(raw),{key:'source'})

    def test_conflicting_or_extra_metadata_rejected(self):
        for key in probe.REPEATED_REPORT_METADATA:
            for values in (('first','second'),('same','same','same')):
                with self.assertRaisesRegex(ValueError,'Duplicate report field'):
                    probe.unique_fields(''.join(key+'='+v+'\n' for v in values).encode())

    def test_duplicate_evidence_fields_rejected(self):
        for key in ('token','auth_success','rf_report_complete','unknown'):
            with self.assertRaisesRegex(ValueError,'Duplicate report field'):
                probe.unique_fields((key+'=1\n'+key+'=1\n').encode())

    def test_session_diagnostics_in_summary_only_when_bound(self):
        diagnostic='session_plist stage=teardown dictionary=1 fields=0'
        self.net+=diagnostic+'\n'
        self.result()
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            self.assertIn(diagnostic,probe.summarize(self.root,self.state)[1])
            (self.root/'receiver.log').write_text(self.net.replace('a'*32,'b'*32))
            self.assertNotIn(diagnostic,probe.summarize(self.root,self.state)[1])

    def test_missing_close(self):self.bt['rf_closed']='0';self.assertFalse(self.result())
    def test_failed_auth(self):self.bt['auth_success']='0';self.assertFalse(self.result())
    def test_early_dependency_failure_reported(self):
        self.bt={'token':'a'*32,'wireless_receiver_prepared':'0','wireless_backend_error':'dependency_upload','wireless_file_operation':'write','wireless_file_errno':'28'}
        self.assertFalse(self.result())
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary=probe.summarize(self.root,self.state)[1]
        self.assertIn('Stopped before SDP/RFCOMM',summary)
        self.assertIn('wireless_file_operation=write',summary)
        self.assertIn('wireless_file_errno=28',summary)

    def test_mac_failure_diagnostic_is_in_summary(self):
        self.bt={'token':'a'*32,'wireless_receiver_prepared':'0','wireless_backend_error':'receiver_early_exit'}
        detail='info_mac_failure stage=select reason=link_missing errno=0 bind_ip=192.0.2.1 interface=uap0 entries=1 ipv4_entries=1 link_entries=0 bind_matches=1 matching_links=0 sdl_len=0 sdl_nlen=0 sdl_alen=0 plist_mac_length=0'
        self.net='token='+self.state['token']+'\n'+detail+'\nstop=info_transport_mac_unresolved\nreceiver_end clients=0 iap_deliveries=0 media_requested=0 status=1\n'
        self.assertFalse(self.result())
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary=probe.summarize(self.root,self.state)[1]
        self.assertIn(detail,summary)
        self.assertIn('stop=info_transport_mac_unresolved',summary)

    def test_mac_selection_counts_are_in_bound_summary(self):
        detail='info_mac_selection interface=uap0 entries=18 ipv4_entries=3 link_entries=10 bind_matches=1 matching_links=2'
        self.net+=detail+'\n'
        self.assertTrue(self.result())
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary=probe.summarize(self.root,self.state)[1]
        self.assertIn(detail,summary)
        self.net=self.net.replace(self.state['token'],'b'*32)
        self.result()
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary=probe.summarize(self.root,self.state)[1]
        self.assertNotIn(detail,summary)

    def test_identification_rejection_separate_from_mfi(self):
        self.bt.update(auth_failure='7427',auth_identify_accepted='0',auth_reject_count='1',auth_reject_tag0='17')
        self.assertFalse(self.result())
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary=probe.summarize(self.root,self.state)[1]
        self.assertIn('MFi acceptance observed: 1',summary)
        self.assertIn('rejected parameter IDs: 17',summary)

    def test_missing_rf_report_is_unknown(self):
        self.bt={'token':'a'*32,'wireless_receiver_prepared':'1','rfcomm_delegated':'1'}
        self.assertFalse(self.result())
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary=probe.summarize(self.root,self.state)[1]
        self.assertIn('exchange may still be running',summary)
        self.assertIn('MFi acceptance observed: unknown (report absent)',summary)
        self.assertIn('collect again',summary)
        self.assertNotIn('Restore this loader session',summary)

    def test_live_progress_without_final_report(self):
        self.bt={'token':'a'*32,'rfcomm_delegated':'1'}
        self.result()
        with (self.root/'sdp.log').open('ab') as out:
            out.write(b'progress v=1 ms=2500 wait=identification_reply connected=1 mfi=1 identified=0 failure=0 stop=0 fault=0 wifi=0 starts=0\n')
            out.write(b'progress v=1 ms=2600 wait=failure_closing mfi=0')
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            ok,summary=probe.summarize(self.root,self.state)
        self.assertFalse(ok)
        self.assertIn('waiting: identification_reply',summary)
        self.assertIn('MFi acceptance observed: 1',summary)
        self.assertNotIn('8 minutes',summary)
        self.assertNotIn('failure_closing',summary)
    def test_progress_requires_session_match(self):
        self.bt={'token':'b'*32,'rfcomm_delegated':'1'}
        self.result()
        with (self.root/'sdp.log').open('ab') as out:
            out.write(b'progress v=1 ms=2500 wait=identification_reply mfi=1\n')
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            ok,summary=probe.summarize(self.root,self.state)
        self.assertFalse(ok);self.assertNotIn('Live snapshot',summary)

    def test_availability_unknown_is_not_negative(self):
        self.bt={'token':'a'*32,'rfcomm_delegated':'1'}
        for fields,expected in (('', 'not recorded by this bundle'),
                                ('carplay_seen=0 carplay_available=0', 'not observed'),
                                ('carplay_seen=1 carplay_available=0', 'unavailable'),
                                ('carplay_seen=1 carplay_available=1', 'available')):
            self.result()
            with (self.root/'sdp.log').open('a') as out:
                out.write('progress v=1 ms=2500 wait=network_handoff_or_deadline mfi=1 '+fields+'\n')
            with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
                summary=probe.summarize(self.root,self.state)[1]
            self.assertIn('0x4300 wireless CarPlay availability: '+expected+'.',summary)

    def test_network_log_session_binding(self):
        (self.root/'network.log').write_text('token='+self.state['token']+'\nsample_done=0\nnetwork_observer_end samples=1 interrupted=0\n')
        self.result()
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary=probe.summarize(self.root,self.state)[1]
        self.assertIn('AP evidence: 1 completed sampling rounds',summary)
        (self.root/'network.log').write_text('token=wrong\nsample_done=0\n')
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary=probe.summarize(self.root,self.state)[1]
        self.assertIn('AP evidence missing or session token mismatch',summary)

    def test_peer_initiated_clean_close(self):
        self.bt.update(rf_close_called='0',rf_close_rc='-1')
        self.assertTrue(self.result())
        self.bt['rf_final_owned']='1';self.assertFalse(self.result())
    def test_failed_local_close_not_accepted(self):
        self.bt.update(rf_close_called='1',rf_close_rc='-1')
        self.assertFalse(self.result())

    def test_record_refusal_reports_implementation_boundary(self):
        self.bt={'token':'a'*32,'rfcomm_delegated':'1'}
        self.net='token='+self.state['token']+'\npair_verify=accepted control_encryption=enabled\nsetup_session=accepted\nevent_connected=1\nrecord_requested=1 media_backend=absent\ncontrol_closed_or_invalid=1\n'
        self.assertFalse(self.result())
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary=probe.summarize(self.root,self.state)[1]
        self.assertIn('receiver rejects RECORD with 461',summary)
        self.assertNotIn('Intermediate capture:',summary)
        self.assertIn('Restore this loader session',summary)

    def test_finished_receiver_overrides_wait_instruction(self):
        self.bt={'token':'a'*32,'rfcomm_delegated':'1'}
        self.net='token='+self.state['token']+'\nrequest_channel=control method=TEARDOWN path=rtsp://fixture bytes=42\nreceiver_end clients=1 iap_deliveries=0 media_requested=0 status=0\n'
        self.assertFalse(self.result())
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary=probe.summarize(self.root,self.state)[1]
        self.assertIn('Receiver has finished',summary)
        self.assertIn('Peer TEARDOWN was also observed',summary)
        self.assertNotIn('finished after peer TEARDOWN',summary)
        self.assertNotIn('Intermediate capture:',summary)
        self.assertIn('Restore this loader session',summary)
        self.net=self.net.replace('a'*32,'b'*32)
        self.result()
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary=probe.summarize(self.root,self.state)[1]
        self.assertNotIn('Receiver has finished',summary)
        self.assertIn('Intermediate capture:',summary)

    def test_lifecycle_diagnostics_preserve_live_session_and_log_loss(self):
        events = (
            'video_command_response=timeout command_stalled cseq=7 video_retained',
            'video_command_response status=200 cseq=7 delayed=1 mono_ms=3000',
            'teardown scope=session reason=response_sent result=closed listener=retained',
            'WR async-log dropped-total=2 capacity=256 record-bytes=1024',
        )
        self.net += '\n'.join(events) + '\n'
        self.result()
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary = probe.summarize(self.root,self.state)[1]
        for event in events:
            self.assertIn(event, summary)
        self.assertNotIn('Receiver has finished', summary)
        (self.root/'receiver.log').write_text(self.net.replace(self.state['token'], 'unbound'))
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary = probe.summarize(self.root,self.state)[1]
        for event in events:
            self.assertNotIn(event, summary)

    def test_media_refusal_after_control_record(self):
        self.bt={'token':'a'*32,'rfcomm_delegated':'1'}
        self.net='token='+self.state['token']+'\nrecord_control=accepted repeated=0 media_backend=absent\nsetup_stream_type=111\nstop=stock_media_adapter_not_implemented\n'
        self.assertFalse(self.result())
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary=probe.summarize(self.root,self.state)[1]
        self.assertIn('requested a media stream',summary)
        self.assertIn('setup_stream_type=111',summary)
        self.assertNotIn('Intermediate capture:',summary)

    def test_pairing_mismatch_and_later_recovery(self):
        self.bt={'token':'a'*32,'rfcomm_delegated':'1'}
        self.net='token='+self.state['token']+'\npair_setup=rejected_stored_peer_mismatch\nresponse_queued status=403 bytes=0 encrypted=0\n'
        self.assertFalse(self.result())
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary=probe.summarize(self.root,self.state)[1]
        self.assertIn('differs from the saved peer',summary)
        self.assertIn('delivery unconfirmed',summary)
        self.assertNotIn('Intermediate capture:',summary)
        self.net+='pairing_store=reused\npair_verify=accepted control_encryption=enabled\n'
        self.result()
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary=probe.summarize(self.root,self.state)[1]
        self.assertNotIn('BLOCKER:',summary)
        self.net=self.net.replace('a'*32,'b'*32)
        self.result()
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary=probe.summarize(self.root,self.state)[1]
        self.assertNotIn('Last receiver response',summary)

    def test_missing_runtime_pf_rules_reported(self):
        (self.root/'firewall.log').write_text('=== pfctl -sr ===\nblock drop in quick on uap0 from any to (uap0)\nquery_exit=0\n')
        self.result()
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            self.assertIn('BLOCKER:',probe.summarize(self.root,self.state)[1])
        (self.root/'firewall.log').write_text('=== pfctl -sr ===\nblock drop in quick on uap0 from any to (uap0)\nquery_exit=137\n')
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            self.assertNotIn('BLOCKER:',probe.summarize(self.root,self.state)[1])

    def test_single_readonly_collect(self):
        class Remote:
            calls=[]
            def run(self,command,read_only=False):
                import re
                self.calls.append((command,read_only))
                marker=re.search(r'WCP_CAPTURE_[0-9a-f]+',command)[0]
                return ('\n'+marker+'\n').join(['a','b','c','d','network','status','','firewall','e','stock'] +
                                              ['video-' + name for name in probe.VIDEO_CAPTURE_FILES] +
                                              ['displayables', 'contexts']).encode()
        remote=Remote()
        with patch.object(probe,'summarize',return_value=(True,'PASS')):probe.collect(remote,self.root,self.state)
        self.assertEqual(len(remote.calls),1);self.assertTrue(remote.calls[0][1])
        self.assertIn('/mnt/app/root/hooks/dmdt_capture gd', remote.calls[0][0])
        self.assertIn('/mnt/app/root/hooks/dmdt_capture gs', remote.calls[0][0])
        self.assertEqual((self.root/'displaymanager-gd.log').read_text(), 'displayables')
        self.assertEqual((self.root/'displaymanager-gs.log').read_text(), 'contexts')
        with patch.object(probe,'summarize',return_value=(True,'PASS')):probe.collect(remote,self.root,self.state)
        history=list(self.root.glob('capture-history.*'))
        self.assertEqual(len(history),1)
        self.assertEqual((history[0]/'loader.log').read_bytes(),b'a')
        self.assertEqual((history[0]/'SUMMARY.txt').read_text(),'PASS')
        self.assertEqual((history[0]/'stock-processes.txt').read_text(),'stock')
        self.assertEqual((history[0]/'carplay_video_service.log').read_text(),
                         'video-carplay_video_service.log')
        for forbidden in ['printf','mkdir','cmp','cksum','dirname']:self.assertNotIn(forbidden,remote.calls[0][0])
    def test_failure_diagnostics_are_session_bound(self):
        self.net+='event_iap_response=rejected status=500 cseq=1 expected=1 channel=event\nreceiver_failure stage=handle reason=unexpected_peer_response source_line=1\n'
        self.assertFalse(self.result())
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary=probe.summarize(self.root,self.state)[1]
        self.assertIn('event_iap_response=rejected status=500',summary)
        self.net=self.net.replace('a'*32,'b'*32);self.result()
        with patch.object(probe.loader,'summarize_hook_load',return_value=(True,'')):
            summary=probe.summarize(self.root,self.state)[1]
        self.assertNotIn('reason=unexpected_peer_response',summary)

    def test_stock_process_query_filters_argv_and_distinguishes_failure(self):
        import subprocess
        # Mock pidin entirely in the host shell: never contacts a HU.
        mock = "pidin() { echo 'PID Arguments'; echo '23 /eso/bin/apps/dio_manager secret-argument'; echo '24 ./bin/apps/btstack'; echo '25 /bin/unrelated private'; return 0; }; "
        command = probe.stock_process_command(self.state['token'])
        data = subprocess.check_output(['/bin/sh', '-c', mock + command])
        self.assertNotIn(b'secret', data); self.assertNotIn(b'private', data)
        (self.root/'stock-processes.txt').write_bytes(data)
        summary = probe.stock_process_summary(self.root, self.state['token'])
        self.assertIn('dio_manager=1', summary)
        self.assertIn('does not prove', summary)
        failed = subprocess.check_output(['/bin/sh', '-c', 'pidin() { return 7; }; ' + command])
        (self.root/'stock-processes.txt').write_bytes(failed)
        self.assertIn('unknown', probe.stock_process_summary(self.root, self.state['token']))

    def test_stock_process_absence_requires_complete_current_capture(self):
        path = self.root/'stock-processes.txt'
        prefix = 'token=' + self.state['token'] + '\n'
        path.write_text(prefix + 'stock_process_exit=0\n')
        self.assertIn('No DIO process observed', probe.stock_process_summary(self.root,self.state['token']))
        for text in [prefix, prefix + 'stock_process_exit=7\n',
                     prefix + prefix + 'stock_process_exit=0\n',
                     'token=stale\nstock_process_exit=0\n',
                     prefix + 'unexpected\nstock_process_exit=0\n',
                     prefix + 'process=dio_manager pid=2\nprocess=btstack pid=2\nstock_process_exit=0\n']:
            path.write_text(text)
            self.assertIn('unknown', probe.stock_process_summary(self.root,self.state['token']))

if __name__=='__main__':unittest.main()
