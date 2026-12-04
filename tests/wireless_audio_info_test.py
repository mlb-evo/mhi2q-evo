"""Independent capability masks: no inferred formats or microphone advertisement."""
import copy
from pathlib import Path
import sys
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
from prepare_wireless_receiver import diagnostic_audio_info, cluster_view_areas, video_info_profile


class AudioInfoTest(unittest.TestCase):
    def test_restrict_saved_capabilities_and_preserve_witnessed_latency(self):
        info = {'audioFormats': [
            {'type': 100, 'audioType': 'media', 'audioOutputFormats': 0x808010,
             'audioInputFormats': 0x10},
            {'type': 101, 'audioType': 'default', 'audioOutputFormats': 0x8000},
            {'type': 100, 'audioType': 'alert', 'audioOutputFormats': 0x800000},
            {'type': 102, 'audioType': 'media', 'audioOutputFormats': 0x800000}],
            'audioLatencies': [
                {'type': 100, 'audioType': 'media', 'inputLatencyMicros': 17,
                 'outputLatencyMicros': 23},
                {'type': 102, 'audioType': 'media', 'outputLatencyMicros': 45}],
            'displays': [{'fixture': 'preserved'}]}
        out = diagnostic_audio_info(copy.deepcopy(info))
        self.assertEqual(out['audioFormats'], [
            {'type': 100, 'audioType': 'media', 'audioOutputFormats': 0x8010},
            {'type': 101, 'audioType': 'default', 'audioOutputFormats': 0x8000}])
        self.assertEqual(out['audioLatencies'], [
            {'type': 100, 'audioType': 'media', 'outputLatencyMicros': 23}])
        self.assertEqual(out['displays'], info['displays'])
        self.assertEqual(diagnostic_audio_info(out), out)

    def test_cluster_views_match_wired_geometry(self):
        main = {'widthPixels': 1024, 'heightPixels': 480}
        cluster = {'type': 111, 'widthPixels': 1440, 'heightPixels': 455}
        info = cluster_view_areas({'displays': [main, cluster]})
        self.assertNotIn('viewAreas', main)
        self.assertEqual(cluster['initialViewArea'], 0)
        self.assertEqual(cluster['adjacentViewAreas'], [])
        self.assertEqual(cluster['viewAreas'], [
            {'originXPixels': 0, 'originYPixels': 0, 'widthPixels': 1440,
             'heightPixels': 454, 'safeArea': dict(zip(
                 ('originXPixels', 'originYPixels', 'widthPixels', 'heightPixels'), safe))}
            for safe in ((350, 75, 740, 300), (120, 115, 350, 265), (525, 75, 390, 300))])
        self.assertEqual(cluster_view_areas(copy.deepcopy(info)), info)
        cluster['heightPixels'] = 570
        with self.assertRaises(ValueError):
            cluster_view_areas(info)

    def test_missing_latency_does_not_invent_measurement(self):
        self.assertEqual(diagnostic_audio_info({})['audioLatencies'], [])

    def test_main_only_omits_cluster_without_mutating_main(self):
        main = {'widthPixels': 1024, 'heightPixels': 480, 'uuid': 'fixture'}
        info = {'displays': [main, {'type': 111, 'widthPixels': 1440, 'heightPixels': 455}]}
        self.assertEqual(video_info_profile(info, main_only=True)['displays'], [main])
        self.assertNotIn('viewAreas', main)


if __name__ == '__main__':
    unittest.main()
