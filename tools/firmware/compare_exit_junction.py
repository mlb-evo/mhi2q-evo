#!/usr/bin/env python3
"""Differential check of the C single-maneuver ExitView identifier port.

Inputs are the generated junctions of compare_exit_records without special
lanes, plus generated well-formed one- and two-direction lane connections.
Native results come from emulate_p5092_exit_junction.run (0x3FBC28); port
results from the tests/exit_identifier_dump driver. Local saved firmware only,
no HU connection.
"""
import argparse
from concurrent.futures import ProcessPoolExecutor
import json
from pathlib import Path
import random
import subprocess
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.compare_exit_records import DIRECTION_SLOTS, junction, line, monotone
from tools.firmware.emulate_p5092_exit_junction import PATHFINDER_SHA256, check, run
from tools.firmware.emulate_p5092_exit_rules import rulesets
from tools.firmware.inspect_p5092_wireless_path import SavedELF

PORT_UNSUPPORTED, PORT_CAPACITY = 0x100, 0x101
MAX_LANES = 8


def well_formed(rng):
    """Lane connections a phone lane plan yields: higher directions on lower
    native lanes, exit lanes contiguous per direction."""
    lanes = rng.randint(1, MAX_LANES)
    directions = sorted(rng.sample((4, 6, 7, 8, 9, 10, 12), rng.choice((1, 2, 2))), reverse=True)
    if len(directions) == 1:
        links = monotone(rng, lanes, directions[0])
    else:
        split = rng.randint(0, lanes - 1)
        shared = rng.random() < 0.4
        first = split + 1 if shared else max(split, 1)
        links = monotone(rng, first, directions[0])
        start = split if shared else first
        if start < lanes:
            links += [(start + f, d, t) for f, d, t in monotone(rng, lanes - start, directions[1])]
        else:
            directions = directions[:1]
    route = rng.choice(directions)
    outgoing = [0] * DIRECTION_SLOTS
    for d in directions:
        outgoing[d] = 1 + max(t for _, dd, t in links if dd == d)
    connections = [[1, int(d == route and rng.random() < 0.5), f, d, t] for f, d, t in links]
    rng.shuffle(connections)
    return dict(connections=connections, entrance=lanes, directions=sum(1 << d for d in directions),
                route=route, bias=rng.choice((0, 1)), outgoing=outgoing, special=[0, 0],
                entrance_mask=[0, 0], exit_mask=[0, 0], override=0)


def junctions(count, seed):
    rng = random.Random(seed)
    values = []
    for _ in range(count):
        if rng.random() < 0.6:
            values.append(well_formed(rng))
        else:
            values.append(dict(junction(rng), special=[0, 0], override=0))
    return values


_STATE = None


def _native(args):
    global _STATE
    library, xml, value = args
    if _STATE is None:
        elf = SavedELF(library, PATHFINDER_SHA256)
        check(elf)
        _STATE = elf, rulesets(xml)
    try:
        return dict(input=value, **run(_STATE[0], _STATE[1], value))
    except Exception as error:  # emulator refusal is a comparison result
        return dict(input=value, error=type(error).__name__ + ': ' + str(error))


def native(library, xml, values, cache, jobs):
    known = {}
    if cache and cache.exists():
        for text in cache.read_text().splitlines():
            row = json.loads(text)
            known[json.dumps(row['input'], sort_keys=True)] = row
    missing = [v for v in values if json.dumps(v, sort_keys=True) not in known]
    if missing:
        with ProcessPoolExecutor(jobs) as pool:
            for index, row in enumerate(pool.map(_native, [(library, xml, v) for v in missing], chunksize=16)):
                known[json.dumps(row['input'], sort_keys=True)] = row
                if cache:
                    with cache.open('a') as out:
                        out.write(json.dumps(row) + '\n')
                if (index + 1) % 500 == 0:
                    print('native', index + 1, '/', len(missing), flush=True)
    return [known[json.dumps(v, sort_keys=True)] for v in values]


def port(dump, values):
    text = subprocess.run([str(dump)], input=''.join(line(v) for v in values), text=True,
                          capture_output=True, check=True).stdout
    return [json.loads(t) for t in text.splitlines()]


def features(row):
    found = {('result', row['result'])}
    for name in ('general', 'reduced'):
        tokens = row[name].split('-')
        found.add((name, 'header', tokens[0]))
        found.add((name, 'records', min(len(tokens) - 1, 9)))
    found.add(('reduced differs', row['general'] != row['reduced']))
    return found


def covering(rows, coverage=4):
    pool = sorted(rows, key=lambda r: len(line(r['input'])))
    found = [features(r) for r in pool]
    need = {}
    for case in found:
        for feature in case:
            need[feature] = min(coverage, need.get(feature, 0) + 1)
    chosen, used = [], set()
    while any(need.values()):
        best = max((i for i in range(len(pool)) if i not in used),
                   key=lambda i: sum(1 for f in found[i] if need[f]))
        used.add(best)
        chosen.append(pool[best])
        for feature in found[best]:
            need[feature] = max(0, need[feature] - 1)
    return chosen


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('library', type=Path)
    parser.add_argument('xml', type=Path, help='saved validityrules.xml')
    parser.add_argument('dump', type=Path, help='built tests/exit_identifier_dump')
    parser.add_argument('--count', type=int, default=6000)
    parser.add_argument('--seed', type=int, default=5092)
    parser.add_argument('--cache', type=Path)
    parser.add_argument('--jobs', type=int, default=8)
    parser.add_argument('--fixture', type=Path, help='write the compared native results')
    args = parser.parse_args()
    values = junctions(args.count, args.seed)
    expected = native(args.library, args.xml, values, args.cache, args.jobs)
    actual = port(args.dump, values)
    refused = [e for e in expected if 'error' in e]
    capacity = [(e, a) for e, a in zip(expected, actual) if 'error' not in e and a['result'] == PORT_CAPACITY]
    compared = [(e, a) for e, a in zip(expected, actual)
                if 'error' not in e and a['result'] != PORT_CAPACITY]
    mismatches = [(e, a) for e, a in compared
                  if (e['result'], e['general'], e['reduced']) != (a['result'], a['general'], a['reduced'])]
    built = sum(1 for e, _ in compared if e['result'] == 1 and e['general'])
    print('cases', len(values), 'compared', len(compared), 'with identifiers', built,
          'native refusals', len(refused), 'port capacity', len(capacity), 'mismatches', len(mismatches))
    for e, a in mismatches[:5]:
        print('native', json.dumps(e))
        print('port  ', json.dumps(a))
    for e in refused[:3]:
        print('refused', json.dumps(e)[:400])
    if args.fixture:
        rows = covering([e for e, _ in compared])
        args.fixture.write_text(''.join(json.dumps(r) + '\n' for r in rows))
        print('fixture cases', len(rows))
    sys.exit(1 if mismatches else 0)


if __name__ == '__main__':
    main()
