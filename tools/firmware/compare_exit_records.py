#!/usr/bin/env python3
"""Differential check of the C ExitView record builder against native ARM.

Deterministic synthetic junctions exercise the three native paths of
libPathfinderApp 0x3FAFB8 (lane connections, two-direction split, special
lane masks). Native results come from emulate_p5092_exit_records.run; port
results from the tests/exit_records_dump driver. Local saved firmware only.
"""
import argparse
from concurrent.futures import ProcessPoolExecutor
import json
from pathlib import Path
import random
import subprocess
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_exit_records import (DIRECTION_SLOTS, PATHFINDER_SHA256,
                                                       check, run)
from tools.firmware.inspect_p5092_wireless_path import SavedELF

PORT_CAPACITY = 0x101  # CP_EXIT_MODEL_CAPACITY
RECORD_CAPACITY = 64  # CP_EXIT_RECORDS_CAPACITY
MAX_LANES = 8


def lane_mask(rng):
    count = rng.choice((0, 1, 2, 3, 4, 5, 6, 8, rng.randint(0, 40)))
    span = max(count, 1)
    style = rng.random()
    if style < 0.25:
        mask = 0
    elif style < 0.75:
        first = rng.randrange(span)
        last = rng.randint(first, span - 1)
        mask = sum(1 << (i % 32) for i in range(first, last + 1))
    else:
        mask = rng.getrandbits(32 if rng.random() < 0.3 else span)
    return [count, mask & 0xFFFFFFFF]


def monotone(rng, lanes, direction):
    pairs, lane, out = [(0, 0)], 0, 0
    while lane < lanes - 1 or (rng.random() < 0.2 and out < 4):
        step = rng.choice(('next', 'next', 'merge', 'fork'))
        if step == 'fork' or lane == lanes - 1:
            out += 1
        elif step == 'merge':
            lane += 1
        else:
            lane, out = lane + 1, out + 1
        pairs.append((lane, out))
    return [(f, direction, t) for f, t in pairs]


def connections(rng):
    if rng.random() < 0.6:
        lanes = rng.randint(1, MAX_LANES - 2)
        directions = rng.sample(range(1, 16), 2)
        split = rng.randint(0, lanes - 1)
        result = monotone(rng, split + 1, directions[0])
        result += [(split + f, d, t) for f, d, t in monotone(rng, lanes - split, directions[1])]
    else:
        result = [(rng.randint(0, 6), rng.randint(0, 15), rng.randint(0, 6))
                  for _ in range(rng.randint(0, 8))]
    if rng.random() < 0.15 and result:
        result = [(f, d, t + 1) for f, d, t in result]
    rng.shuffle(result)
    kinds = (0, 1, 1, 1, 2, 3, 3, 4, 5, 6, 9)
    return [[rng.choice(kinds), int(rng.random() < 0.2), f, d, t] for f, d, t in result]


def junction(rng):
    links = connections(rng) if rng.random() < 0.6 else []
    directions = sorted({c[3] for c in links} & set(range(1, 16)))
    if rng.random() < 0.7:
        mask = sum(1 << d for d in rng.sample(range(1, 16), 2))
    elif directions and rng.random() < 0.5:
        mask = sum(1 << d for d in directions)
    else:
        mask = rng.getrandbits(16)
    candidates = [d for d in range(1, 16) if mask >> d & 1] + [c[3] for c in links]
    route = rng.choice(candidates) if candidates and rng.random() < 0.85 else rng.choice((-1, 0, 7, 99))
    outgoing = [rng.choice((0, 1, 1, 2, 2, 3, 4)) for _ in range(DIRECTION_SLOTS)]
    special = rng.choice(([0, 0], [0, 0], [1, 0], [0, 1], [2, 0], [0, 2]))
    override = rng.choice((0, 0, 0, rng.randint(1, MAX_LANES), -1))
    return dict(connections=links, entrance=rng.choice((0, rng.randint(1, MAX_LANES))),
                directions=mask, route=route, bias=rng.choice((0, 1)), outgoing=outgoing,
                special=special, entrance_mask=lane_mask(rng), exit_mask=lane_mask(rng),
                override=override)


def junctions(count, seed):
    rng = random.Random(seed)
    values = [junction(rng) for _ in range(count)]
    # Records beyond the port capacity must be refused, not truncated.
    values.append(dict(values[0], connections=[], special=[0, 0], directions=(1 << 6) | (1 << 8),
                       entrance=200, override=0))
    return values


def line(j):
    fields = [j['override'], j['entrance'], j['directions'], j['route'], j['bias'], *j['special'],
              *j['entrance_mask'], *j['exit_mask'], *j['outgoing'], len(j['connections'])]
    for c in j['connections']:
        fields += c
    return ' '.join(str(v) for v in fields) + '\n'


_ELF = None


def _native(args):
    global _ELF
    library, value = args
    if _ELF is None:
        _ELF = SavedELF(library, PATHFINDER_SHA256)
        check(_ELF)
    try:
        return dict(input=value, **run(_ELF, value))
    except Exception as error:  # emulator refusal is a comparison result
        return dict(input=value, error=type(error).__name__ + ': ' + str(error))


def key(value):
    return json.dumps(value, sort_keys=True)


def native(library, values, cache, jobs):
    known = {}
    if cache and cache.exists():
        for text in cache.read_text().splitlines():
            row = json.loads(text)
            known[key(row['input'])] = row
    missing = [v for v in values if key(v) not in known]
    if missing:
        with ProcessPoolExecutor(jobs) as pool:
            for index, row in enumerate(pool.map(_native, [(library, v) for v in missing], chunksize=16)):
                known[key(row['input'])] = row
                if cache:
                    with cache.open('a') as out:
                        out.write(json.dumps(row) + '\n')
                if (index + 1) % 1000 == 0:
                    print('native', index + 1, '/', len(missing), flush=True)
    return [known[key(v)] for v in values]


def port(dump, values):
    text = subprocess.run([str(dump)], input=''.join(line(v) for v in values), text=True,
                          capture_output=True, check=True).stdout
    return [json.loads(t) for t in text.splitlines()]


def beyond_port(row):
    return len(row['records']) > RECORD_CAPACITY or any(
        not 0 <= value <= 255 for r in row['records'] for value in r)


def path(row):
    j = row['input']
    if row['result'] == 1:
        return 'connected'
    special = 1 if j['special'][0] else j['special'][1]
    return 'special' if special == 1 else 'split'


def features(row):
    found = {('path', path(row)), ('records', min(len(row['records']), 9))}
    for r in row['records']:
        found.update({('kind', r[5]), ('forced', r[3]), ('recommended', r[4])})
    return found


FIXTURE_COVERAGE = 6


def covering(rows):
    found = [features(r) for r in rows]
    need = {}
    for case in found:
        for feature in case:
            need[feature] = min(FIXTURE_COVERAGE, need.get(feature, 0) + 1)
    chosen, used = [], set()
    while any(need.values()):
        best = max((i for i in range(len(rows)) if i not in used),
                   key=lambda i: sum(1 for f in found[i] if need[f]))
        used.add(best)
        chosen.append(rows[best])
        for feature in found[best]:
            need[feature] = max(0, need[feature] - 1)
    return chosen


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('library', type=Path)
    parser.add_argument('dump', type=Path, help='built tests/exit_records_dump')
    parser.add_argument('--generated', type=int, default=6000)
    parser.add_argument('--seed', type=int, default=5092)
    parser.add_argument('--cache', type=Path)
    parser.add_argument('--jobs', type=int, default=8)
    parser.add_argument('--fixture', type=Path, help='write a covering set of native results')
    args = parser.parse_args()
    values = junctions(args.generated, args.seed)
    expected = native(args.library, values, args.cache, args.jobs)
    actual = port(args.dump, values)
    refused = [e for e in expected if 'error' in e]
    compared, capacity, mismatches, paths = [], 0, [], {}
    for e, a in zip(expected, actual):
        if 'error' in e:
            continue
        if beyond_port(e):
            capacity += 1
            if a['result'] != PORT_CAPACITY:
                mismatches.append((e, a))
            continue
        compared.append(e)
        paths[path(e)] = paths.get(path(e), 0) + 1
        if (e['result'], e['records']) != (a['result'], a['records']):
            mismatches.append((e, a))
    print('junctions:', len(values), 'compared:', len(compared), 'paths:', dict(sorted(paths.items())),
          'beyond port capacity:', capacity, 'native refusals:', len(refused),
          'mismatches:', len(mismatches))
    for e, a in mismatches[:5]:
        print('NATIVE', json.dumps(e))
        print('PORT  ', json.dumps(a))
    for e in refused[:3]:
        print('REFUSED', json.dumps(e))
    if args.fixture:
        chosen = covering(compared)
        args.fixture.write_text(''.join(json.dumps(e, separators=(',', ':')) + '\n' for e in chosen))
        print('fixture cases:', len(chosen))
    sys.exit(1 if mismatches or refused else 0)


if __name__ == '__main__':
    main()
