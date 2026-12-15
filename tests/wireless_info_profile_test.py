"""Decode the native profile independently; no saved capture or plist input."""
from pathlib import Path
import sys
import unittest
import subprocess
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
from wireless_info_profile import profile


class InfoProfileTest(unittest.TestCase):
    def check_video(self, info, encoded):
        video = info['videoPlaybackInfo']
        self.assertEqual(set(video), {'videoPlaybackAllowed', 'featuresEx', 'playbackCapabilities'})
        self.assertIs(video['videoPlaybackAllowed'], False)
        self.assertEqual(video['featuresEx'], encoded)
        capabilities = video['playbackCapabilities']
        self.assertEqual(set(capabilities), {
            'supportsOfflineHLS', 'supportsAirPlayVideoWithSharePlay', 'supportsInterstitials',
            'supportsIntegratedTimeline', 'supportsAVMetrics', 'supportsUIForAudioOnlyContent',
            'supportsFPSSecureStop'})
        for value in capabilities.values():
            self.assertIs(value, False)

    def test_complete_native_profile(self):
        info = profile('02:00:00:00:00:01', '02:00:00:00:00:03')
        self.assertEqual(info['deviceID'], '02:00:00:00:00:01')
        self.assertEqual(info['bluetoothIDs'], ['02:00:00:00:00:03'])
        self.assertEqual(info['macAddress'], '00:00:00:00:00:00')
        self.assertEqual(info['sourceVersion'], '950.7.1')
        self.assertEqual(info['model'], 'AUDI 7369')
        self.assertEqual(info['features'], 0x615653aee2)
        self.assertEqual(info['extendedFeatures'], ['vocoderInfo', 'enhancedRequestCarUI'])
        self.assertIs(info['keepAliveLowPower'], False)
        self.assertIs(info['keepAliveSendStatsAsBody'], True)
        self.assertEqual(info['modes']['appStates'][1]['speechMode'], -1)
        self.assertEqual(info['modes']['resources'], [
            {'resourceID': resource_id, 'transferType': 1, 'transferPriority': 100,
             'takeConstraint': 100, 'borrowConstraint': 100}
            for resource_id in (1, 2)])
        # Independent literal vectors: DiPlay 292b2dd, 48k, microphone + buffered.
        self.assertEqual(info['audioFormats'], [
            {'type': 100, 'audioType': 'compatibility', 'audioOutputFormats': 0xc3fc,
             'audioInputFormats': 0x4154},
            {'type': 101, 'audioType': 'compatibility', 'audioOutputFormats': 0xc3fc},
            {'type': 100, 'audioType': 'default', 'audioOutputFormats': 0x7000c3fc,
             'audioInputFormats': 0x70004154},
            {'type': 100, 'audioType': 'alert', 'audioOutputFormats': 0x7000c3fc},
            {'type': 100, 'audioType': 'media', 'audioOutputFormats': 0xc3fc},
            {'type': 100, 'audioType': 'telephony', 'audioOutputFormats': 0x70004154,
             'audioInputFormats': 0x70004154},
            {'type': 100, 'audioType': 'speechRecognition', 'audioOutputFormats': 0x70004154,
             'audioInputFormats': 0x70004154},
            {'type': 101, 'audioType': 'default', 'audioOutputFormats': 0x7000c3fc},
            {'type': 102, 'audioType': 'media', 'audioOutputFormats': 0x800000},
            {'type': 103, 'audioType': 'media', 'audioOutputFormats': 0x400000, 'audioOutputFormatsExtended': [23]}])
        self.assertEqual(info['mainBufferedInfo'], {})
        # Playback V2 is advertised but never allowed (user decision 2026-12-09).
        self.check_video(info, '465TVmEAAAAB')
        # Independent literal rows, including omitted audioType and type102/default.
        self.assertEqual(info['audioLatencies'], [
            dict({'type': stream_type, 'inputLatencyMicros': 0, 'outputLatencyMicros': 0},
                 **({'audioType': role} if role is not None else {}))
            for stream_type, role in (
                (100, None), (100, 'default'), (100, 'media'), (100, 'telephony'),
                (100, 'speechRecognition'), (100, 'alert'), (101, None),
                (101, 'default'), (102, 'default'))])
        main, cluster = info['displays']
        self.assertEqual(main['type'], 110)
        self.assertEqual((main['widthPixels'], main['heightPixels'], main['maxFPS']), (1024, 480, 30))
        self.assertEqual((cluster['type'], cluster['widthPixels'], cluster['heightPixels']), (111, 1440, 455))
        self.assertEqual(cluster['initialURL'], 'maps:/car/instrumentcluster/map')
        self.assertEqual(cluster['viewAreas'], [
            {'originXPixels': 0, 'originYPixels': 0, 'widthPixels': 1440,
             'heightPixels': 454, 'safeArea': dict(zip(
                 ('originXPixels', 'originYPixels', 'widthPixels', 'heightPixels'), safe))}
            for safe in ((350, 75, 740, 300), (120, 115, 350, 265), (525, 75, 390, 300))])
        self.assertEqual([hid['name'] for hid in info['hidDevices']],
                         ['Eso_Playback', 'Eso_Telephony', 'Eso_Knob', 'Eso_TrackPad'])
        self.assertEqual([len(hid['hidDescriptor']) for hid in info['hidDevices']], [31, 23, 75, 90])
        self.assertTrue(all(hid['displayUUID'] == main['uuid'] for hid in info['hidDevices']))
        self.assertEqual(len(info['oemIcon']), 19255)

    def test_wired_uses_the_same_native_builder(self):
        wired = profile('02:11:22:33:44:55', '', transport='wired')
        identity = {key: wired[key] for key in (
            "deviceID", "macAddress", "model", "name", "sourceVersion", "features")}
        self.assertEqual(identity, {
            'deviceID': '02:11:22:33:44:55', 'macAddress': '02:11:22:33:44:55',
            'model': 'AUDI 7369', 'name': 'MMI Wireless Diagnostic',
            'sourceVersion': '950.7.1', 'features': 0x144440b80})
        wireless = profile('02:11:22:33:44:55', '02:00:00:00:00:03')
        self.assertEqual(wired['deviceID'], wireless['deviceID'])
        self.assertEqual(wired['model'], wireless['model'])
        self.assertEqual(wired['name'], wireless['name'])
        self.assertEqual(wired['sourceVersion'], wireless['sourceVersion'])
        self.assertEqual(set(wired), set(identity) | {'displays', 'hidDevices', 'modes', 'audioFormats', 'audioLatencies',
            'manufacturer', 'nightMode', 'oemIcon', 'oemIconLabel', 'oemIconVisible', 'rightHandDrive',
            'statusFlags', 'extendedFeatures', 'keepAliveLowPower', 'keepAliveSendStatsAsBody', 'limitedUI',
            'mainBufferedInfo', 'videoPlaybackInfo'})
        self.assertEqual(wired['mainBufferedInfo'], {})
        self.check_video(wired, 'gQtERAEAAAAB')
        self.assertEqual(wired['statusFlags'], 4)
        self.assertEqual(wired['extendedFeatures'], ['vocoderInfo', 'enhancedRequestCarUI'])
        self.assertIs(wired['keepAliveLowPower'], False)
        self.assertIs(wired['keepAliveSendStatsAsBody'], True)
        self.assertIs(wired['limitedUI'], False)
        self.assertEqual(wired['displays'], wireless['displays'])
        self.assertEqual(wired['displays'][0], {
            'features': 2, 'heightPhysical': 88, 'heightPixels': 480, 'maxFPS': 30,
            'type': 110, 'uuid': 'e5f7a68d-7b0f-4305-984b-974f677a150b',
            'widthPhysical': 188, 'widthPixels': 1024})
        self.assertEqual(wired['hidDevices'], [wireless['hidDevices'][0], wireless['hidDevices'][2]])
        self.assertEqual(wired['hidDevices'][1]['name'], 'Eso_Knob')
        self.assertEqual(wired['modes']['resources'], [{
            'resourceID': resource_id, 'transferType': 1, 'transferPriority': 100,
            'takeConstraint': 100, 'borrowConstraint': 100}
            for resource_id in (1, 2)])
        self.assertEqual(wired['modes']['appStates'], wireless['modes']['appStates'])
        for key in ('manufacturer', 'nightMode', 'oemIcon', 'oemIconLabel', 'oemIconVisible', 'rightHandDrive'):
            self.assertEqual(wired[key], wireless[key])
        self.assertEqual(len(wired['oemIcon']), 19255)
        # Incomplete wired media cannot inherit wireless audio/pairing claims.
        # WLAN role rows for types 100/101, limited to wired PCM (item 13).
        self.assertEqual(wired['audioFormats'], [
            {'type': 100, 'audioType': 'compatibility', 'audioOutputFormats': 32784, 'audioInputFormats': 16},
            {'type': 101, 'audioType': 'compatibility', 'audioOutputFormats': 16},
            {'type': 100, 'audioType': 'default', 'audioOutputFormats': 32784, 'audioInputFormats': 16},
            {'type': 100, 'audioType': 'alert', 'audioOutputFormats': 16},
            {'type': 100, 'audioType': 'media', 'audioOutputFormats': 32768},
            {'type': 100, 'audioType': 'telephony', 'audioOutputFormats': 16, 'audioInputFormats': 16},
            {'type': 100, 'audioType': 'speechRecognition', 'audioOutputFormats': 16, 'audioInputFormats': 16},
            {'type': 101, 'audioType': 'default', 'audioOutputFormats': 16},
            {'type': 103, 'audioType': 'media', 'audioOutputFormats': 0x400000, 'audioOutputFormatsExtended': [23]}])
        # Explicit selectors match every admitted format; values retain the
        # saved P5092 generic and voice declarations, not measured delays.
        self.assertEqual(wired['audioLatencies'], [
            {'type': 100, 'inputLatencyMicros': 95000, 'outputLatencyMicros': 80000},
            {'type': 100, 'audioType': 'default', 'inputLatencyMicros': 95000, 'outputLatencyMicros': 80000},
            {'type': 100, 'audioType': 'media', 'inputLatencyMicros': 95000, 'outputLatencyMicros': 80000},
            {'type': 100, 'audioType': 'telephony', 'inputLatencyMicros': 85000, 'outputLatencyMicros': 80000},
            {'type': 100, 'audioType': 'speechRecognition', 'inputLatencyMicros': 85000, 'outputLatencyMicros': 80000},
            {'type': 100, 'audioType': 'alert', 'inputLatencyMicros': 95000, 'outputLatencyMicros': 80000},
            {'type': 101, 'inputLatencyMicros': 95000, 'outputLatencyMicros': 80000},
            {'type': 101, 'audioType': 'default', 'inputLatencyMicros': 95000, 'outputLatencyMicros': 80000}])
        self.assertNotIn('bluetoothIDs', wired)
        self.assertEqual(wireless['features'], 0x615653aee2)

    def test_invalid_identity_cannot_alias_transport_placeholder(self):
        for invalid in ('00:00:00:00:00:00', '02:00:00:00:00', '02:00:00:00:00:GG'):
            with self.subTest(identity=invalid), self.assertRaises(subprocess.CalledProcessError):
                profile(invalid, '02:00:00:00:00:03')

    def test_main_only_preserves_main_and_hid(self):
        both = profile('02:00:00:00:00:01', '02:00:00:00:00:03')
        main = profile('02:00:00:00:00:01', '02:00:00:00:00:03', cluster=False)
        self.assertEqual(main['displays'], both['displays'][:1])
        self.assertEqual(main['hidDevices'], both['hidDevices'])
        self.assertEqual(main['audioFormats'], both['audioFormats'])
        self.assertEqual(main['audioLatencies'], both['audioLatencies'])
        wired = profile('02:11:22:33:44:55', '', transport='wired', cluster=False)
        self.assertEqual(wired['displays'], main['displays'])


if __name__ == '__main__':
    unittest.main()
