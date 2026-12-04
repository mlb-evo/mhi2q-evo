#!/usr/bin/env python3
"""Summarize saved receiver timing diagnostics; never opens a network connection."""
import argparse
import json
from pathlib import Path
import statistics

WAIT_REASONS = ('not_ready', 'mode', 'iap', 'video', 'space')
NS_PER_MS = 1_000_000


def fields(line):
    return dict(part.split('=', 1) for part in line.split() if '=' in part)


def distribution(values):
    if not values:
        return None
    ordered = sorted(values)
    return {'count': len(values), 'median_ms': statistics.median(values) / NS_PER_MS,
            'max_ms': ordered[-1] / NS_PER_MS}


def summarize(lines):
    queued = {}
    unfinished = 0
    written = []
    stages = {}
    for line in lines:
        row = fields(line)
        if row.get('control_connected') == '1':
            unfinished += len(queued)
            queued.clear()
        if row.get('dsicarplay') == 'input_latency':
            if row.get('stage') == 'queued':
                if row['cseq'] in queued:
                    unfinished += 1
                queued[row['cseq']] = row
            elif row.get('stage') == 'written':
                # CSeq restarts with a new event connection. Pair only the latest
                # matching queued observation; never reuse it for another session.
                written.append((row, queued.pop(row['cseq'], {})))
        elif line.startswith('receiver_latency stage='):
            name = row['stage']
            peak = int(row['max_ns'])
            if name not in stages or peak > stages[name]['max_ns']:
                stages[name] = {'max_ns': peak, 'max_at_ns': int(row['max_at_ns'])}
    result = {'completed_inputs': len(written), 'pending_observations': len(queued) + unfinished,
              'queue': distribution([int(w['queue_ns']) for w, _ in written]),
              'write_interval': distribution([int(w['write_ns']) for w, _ in written]),
              'total': distribution([int(w['total_ns']) for w, _ in written]),
              'observed_head_waits': {name: sum(q.get('wait_' + name) == '1' for _, q in written)
                                      for name in WAIT_REASONS},
              'wait_diagnostics_inputs': sum('wait_samples' in q for _, q in written),
              'wake_observation': distribution([int(q['wake_ns']) - int(q['received_ns'])
                                                for _, q in written
                                                if int(q.get('wake_ns', '0')) >=
                                                int(q.get('received_ns', '1'))]),
              'send_eagain': sum(int(w.get('send_eagain', '0')) for w, _ in written),
              'send_syscall': distribution([int(w['send_ns']) for w, _ in written
                                            if 'send_ns' in w]),
              'stage_peaks': {name: {'max_ms': v['max_ns'] / NS_PER_MS,
                                     'start_ns': v['max_at_ns']}
                              for name, v in stages.items()}}
    result['slowest_inputs'] = [
        {'cseq': w['cseq'], 'rpc': w.get('rpc'),
         'queue_ms': int(w['queue_ns']) / NS_PER_MS,
         'write_ms': int(w['write_ns']) / NS_PER_MS,
         'total_ms': int(w['total_ns']) / NS_PER_MS,
         'received_ns': int(q['received_ns']) if 'received_ns' in q else None,
         'written_ns': int(w['written_ns']) if 'written_ns' in w else None,
         'observed_blockers': [name for name in WAIT_REASONS if q.get('wait_' + name) == '1']
                              if 'wait_samples' in q else None,
         'blocking_cseq': {name: int(q[name + '_cseq']) for name in ('mode', 'iap', 'video')
                           if int(q.get(name + '_cseq', '0'))}}
        for w, q in sorted(written, key=lambda item: int(item[0]['total_ns']), reverse=True)[:5]]
    if not result['wait_diagnostics_inputs']:
        result['observed_head_waits'] = None
    if not any('send_eagain' in w for w, _ in written):
        result['send_eagain'] = None
    # Peaks include scheduler preemption; sampled waits do not measure durations.
    result['measurement_scope'] = 'receiver only; no phone-processing or input-to-frame correlation'
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path, help='collect directory or receiver log')
    args = parser.parse_args()
    path = args.capture
    if path.is_dir():
        path /= 'capture.bt_wireless_receiver.log'
    with path.open(errors='replace') as stream:
        print(json.dumps(summarize(stream), indent=2))


if __name__ == '__main__':
    main()
