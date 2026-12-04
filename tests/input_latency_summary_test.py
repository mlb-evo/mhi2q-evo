#!/usr/bin/env python3
import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location(
    'input_latency', Path(__file__).resolve().parents[1] / 'tools/wireless/inspect_input_latency.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class SummaryTest(unittest.TestCase):
    def test_units_pairing_and_clock_scope(self):
        report = module.summarize([
            'dsicarplay=input_latency stage=queued cseq=2 received_ns=1000000 '
            'wake_ns=3000000 wait_samples=2 wait_video=1 wait_mode=0',
            'dsicarplay=input_latency stage=written cseq=2 queue_ns=5000000 '
            'write_ns=2000000 total_ns=7000000 send_ns=1000000 send_eagain=1',
            # Legacy diagnostics still contribute timings but cannot claim no blockers.
            'dsicarplay=input_latency stage=queued cseq=2 received_ns=1000000',
            'dsicarplay=input_latency stage=written cseq=2 queue_ns=1000000 '
            'write_ns=2000000 total_ns=3000000',
            'dsicarplay=input_latency stage=queued cseq=3 received_ns=1000000',
            'receiver_latency stage=video max_ns=9000000 max_at_ns=50000000',
            'receiver_latency stage=video max_ns=1000000 max_at_ns=60000000'])
        self.assertEqual(report['total'], {'count': 2, 'median_ms': 5, 'max_ms': 7})
        self.assertEqual(report['observed_head_waits']['video'], 1)
        self.assertEqual(report['wait_diagnostics_inputs'], 1)
        self.assertEqual(report['pending_observations'], 1)
        self.assertEqual(report['wake_observation']['median_ms'], 2)
        self.assertEqual(report['stage_peaks']['video'], {'max_ms': 9, 'start_ns': 50000000})
        self.assertEqual(report['send_eagain'], 1)

    def test_reconnect_does_not_pair_stale_input(self):
        report = module.summarize([
            'dsicarplay=input_latency stage=queued cseq=1 received_ns=1 wait_samples=3 wait_video=1',
            'control_connected=1',
            'dsicarplay=input_latency stage=written cseq=1 queue_ns=1000000 '
            'write_ns=1000000 total_ns=2000000'])
        self.assertEqual(report['pending_observations'], 1)
        self.assertEqual(report['wait_diagnostics_inputs'], 0)
        self.assertIsNone(report['slowest_inputs'][0]['observed_blockers'])

    def test_empty_capture(self):
        report = module.summarize([])
        self.assertIsNone(report['total'])
        self.assertIsNone(report['observed_head_waits'])
        self.assertIsNone(report['send_eagain'])


if __name__ == '__main__':
    unittest.main()
