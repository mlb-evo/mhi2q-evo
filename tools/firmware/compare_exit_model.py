#!/usr/bin/env python3
"""Differential check of the C ExitView model port against native ARM emulation.

Inputs are the saved HUD identifier dictionary plus deterministic generated
identifiers (valid layouts and mutations). Native results come from
emulate_p5092_exit_identifier.run(full=True); port results from the
tests/exit_model_dump driver. Local saved firmware only, no HU connection.
"""
import argparse
from concurrent.futures import ProcessPoolExecutor
import json
from pathlib import Path
import random
import struct
import subprocess
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_exit_identifier import PATHFINDER_SHA256, SavedELF, corpus, run

HEX = '0123456789abcdef'
HEADERS = (0x80, 0x82, 0x84, 0x90, 0x94, 0x96)
MAX_ENTRANCE_LANES = 6


def mapping(rng, lanes):
    """Monotone entrance->exit lane pairs over lanes, exits from 0 contiguous."""
    pairs, lane, out = [(lanes[0], 0)], lanes[0], 0
    while lane < lanes[-1] or (rng.random() < 0.2 and out < 4):
        step = rng.choice(('next', 'next', 'next', 'merge', 'fork'))
        if step == 'fork' or lane == lanes[-1]:
            out += 1
        elif step == 'merge':
            lane += 1
        else:
            lane, out = lane + 1, out + 1
        pairs.append((lane, out))
    return pairs


def flags(rng):
    value = 0
    if rng.random() < 0.35:
        value |= 1
    if rng.random() < 0.1:
        value |= 2
    if rng.random() < 0.15:
        value |= 8
    if rng.random() < 0.05:
        value |= 4
    return value


def leg_records(rng):
    lanes = rng.randint(1, MAX_ENTRANCE_LANES)
    directions = sorted(rng.sample(range(1, 16), rng.choice((1, 2, 2, 2))), reverse=True)
    if len(directions) == 1:
        return [(f, directions[0], t) for f, t in mapping(rng, list(range(lanes)))]
    split = rng.randint(0, lanes - 1)
    shared = rng.random() < 0.4
    first = list(range(0, split + 1)) if shared else list(range(0, max(split, 1)))
    second = list(range(split if shared else len(first), lanes)) or [first[-1]]
    records = [(f, directions[0], t) for f, t in mapping(rng, first)]
    records += [(f, directions[1], t) for f, t in mapping(rng, second)]
    return records


def token(record, flag):
    f, d, t = record
    return HEX[f] + HEX[d] + HEX[t] + HEX[flag]


def generated(rng):
    header = rng.choice(HEADERS) if rng.random() < 0.9 else rng.randrange(256)
    records = leg_records(rng)
    tokens = [token(r, flags(rng)) for r in records]
    extras = []
    if rng.random() < 0.4:
        route = rng.choice(sorted({d for _, d, _ in records}))
        route_records = [r for r in records if r[1] == route]
        exits = sorted({t for _, _, t in route_records})
        second = leg_records(rng)
        second = [r for r in second if r[0] <= exits[-1]] or [(0, 8, 0)]
        for f, d, t in second:
            source = rng.choice([r for r in route_records if r[2] == f])
            tokens.append(token(source, flags(rng)) + HEX[d] + HEX[t])
        if rng.random() < 0.3:
            source = rng.choice(route_records)
            extras.append(token(source, flags(rng)) + HEX[rng.choice([d for _, d, _ in second])] + HEX[rng.randint(0, 3)])
    for _ in range(rng.choice((0, 0, 1, 2))):
        d = rng.choice(records)[1]
        extras.append(token((rng.randint(0, MAX_ENTRANCE_LANES), d, rng.randint(0, 4)), flags(rng)))
    rng.shuffle(tokens)
    identifier = '%02x-' % header + '-'.join(tokens)
    if extras:
        identifier += '+' + '+'.join(extras)
    return identifier


def mutate(rng, identifier):
    chars = list(identifier)
    for _ in range(rng.randint(1, 3)):
        at = rng.randrange(len(chars))
        if chars[at] in '-+':
            continue
        chars[at] = rng.choice(HEX)
    if rng.random() < 0.2:
        chars.append(rng.choice(('-', '-0801', '+', '+08', '-08')))
    return ''.join(chars)


def identifiers(hud, count, seed):
    rng = random.Random(seed)
    values = [identifier for identifier, _ in corpus(hud)] if hud else []
    values += ['', '80', 'zz', '80-', '80-0801-', '80-08011', '80-0801-0802', '80-0811-0801',
               '80-0801-1801', '80-0901-1801-2701', '80-080590-180470', '80-0801+0811',
               '80-0801-0821', '80-0801-0702-1700-1800']
    seen, target = set(values), len(values) + count
    while len(values) < target:
        value = generated(rng)
        if rng.random() < 0.25:
            value = mutate(rng, value)
        if value not in seen:
            seen.add(value)
            values.append(value)
    return values


_ELF = None


def _native(args):
    global _ELF
    library, identifier = args
    if _ELF is None:
        _ELF = SavedELF(library, PATHFINDER_SHA256)
    try:
        return run(_ELF, identifier, full=True)
    except Exception as error:  # emulator refusal is a comparison result
        return dict(identifier=identifier, error=type(error).__name__ + ': ' + str(error))


def native(library, values, cache, jobs):
    known = {}
    if cache and cache.exists():
        for line in cache.read_text().splitlines():
            row = json.loads(line)
            known[row['identifier']] = row
    missing = [v for v in values if v not in known]
    if missing:
        with ProcessPoolExecutor(jobs) as pool:
            for index, row in enumerate(pool.map(_native, [(library, v) for v in missing], chunksize=16)):
                known[row['identifier']] = row
                if cache:
                    with cache.open('a') as out:
                        out.write(json.dumps(row) + '\n')
                if (index + 1) % 500 == 0:
                    print('native', index + 1, '/', len(missing), flush=True)
    return [known[v] for v in values]


def port(dump, values):
    text = subprocess.run([str(dump)], input=''.join(v + '\n' for v in values), text=True,
                          capture_output=True, check=True).stdout
    return [json.loads(line) for line in text.splitlines()]


def f32(value):
    return struct.unpack('<f', struct.pack('<f', value))[0]


def normalized(row):
    if 'error' in row:
        return row
    if row['result'] != 1:
        return dict(identifier=row['identifier'], result=row['result'])
    prepared = []
    for leg in row['prepared']:
        prepared.append(dict(
            rows=[r[:2] + [f32(r[2]), f32(r[3])] + r[4:] for r in leg['rows']],
            extras=[r[:2] + [f32(r[2]), f32(r[3])] + r[4:] for r in leg['extras']],
            events=[[f32(e[0])] + e[1:] for e in leg['events']]))
    return dict(identifier=row['identifier'], result=row['result'], legs=row['legs'], prepared=prepared)


PORT_UNSUPPORTED = 0x100  # CP_EXIT_MODEL_UNSUPPORTED


def native_undefined(row):
    """A successful native result whose extra lane names a direction absent from
    its leg: 136A468 then reads before its row vector (garbage, not a result)."""
    if 'error' in row or row.get('result') != 1:
        return False
    return any(extra[1] not in {r[1] for r in leg['records']}
               for leg in row['legs'] for extra in leg['extras'])


def features(row):
    found = {('result', row['result'])}
    if row['result'] != 1:
        return found
    legs = row['legs']
    found.add(('legs', len(legs)))
    found.add(('kind events', bool(legs[0]['header'] & 0x10)))
    for k, leg in enumerate(legs):
        found.add(('records > 16', len(leg['records']) > 16))
        found.add(('directions', k, len(leg['directions'])))
        found.add(('extras', k, bool(leg['extras'])))
    for k, prepared in enumerate(row['prepared']):
        for event in prepared['events']:
            found.add(('event', k) + tuple(event[:4]))
        for r in prepared['rows']:
            found.update({('entrance width', r[4]), ('outgoing width', r[5]), ('fork last', r[6]),
                          ('fork first', r[7])})
    return found


FIXTURE_COVERAGE = 8  # distinct cases per observed feature, where available


def covering(rows):
    """Greedy set of cases covering every observed feature FIXTURE_COVERAGE times."""
    pool = sorted(rows, key=lambda r: len(r['identifier']))
    found = [features(r) for r in pool]
    need = {}
    for case in found:
        for feature in case:
            need[feature] = min(FIXTURE_COVERAGE, need.get(feature, 0) + 1)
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
    parser.add_argument('hud', type=Path)
    parser.add_argument('dump', type=Path, help='built tests/exit_model_dump')
    parser.add_argument('--generated', type=int, default=6000)
    parser.add_argument('--seed', type=int, default=5092)
    parser.add_argument('--cache', type=Path)
    parser.add_argument('--jobs', type=int, default=8)
    parser.add_argument('--fixture', type=Path, help='write the compared native results')
    args = parser.parse_args()
    values = identifiers(args.hud, args.generated, args.seed)
    expected = [normalized(r) for r in native(args.library, values, args.cache, args.jobs)]
    actual = [normalized(r) for r in port(args.dump, values)]
    refused = [e for e in expected if 'error' in e]
    undefined = [(e, a) for e, a in zip(expected, actual) if native_undefined(e)]
    wrong_refusals = [e for e, a in undefined if a.get('result') != PORT_UNSUPPORTED]
    compared = [(e, a) for e, a in zip(expected, actual) if 'error' not in e and not native_undefined(e)]
    mismatches = [(e, a) for e, a in compared if e != a]
    results = {}
    for e, _ in compared:
        results[e['result']] = results.get(e['result'], 0) + 1
    print('identifiers:', len(values), 'compared:', len(compared), 'native refusals:', len(refused),
          'native out-of-bounds (port refuses):', len(undefined),
          'results:', dict(sorted(results.items())), 'mismatches:', len(mismatches) + len(wrong_refusals))
    for e in wrong_refusals[:3]:
        print('NOT REFUSED', e['identifier'])
    for e, a in mismatches[:5]:
        print('NATIVE', json.dumps(e))
        print('PORT  ', json.dumps(a))
    for e in refused[:3]:
        print('REFUSED', json.dumps(e))
    if args.fixture:
        chosen = covering([e for e, _ in compared])
        args.fixture.write_text(''.join(json.dumps(e, separators=(',', ':')) + '\n' for e in chosen))
        print('fixture cases:', len(chosen))
    sys.exit(1 if mismatches or wrong_refusals else 0)


if __name__ == '__main__':
    main()
