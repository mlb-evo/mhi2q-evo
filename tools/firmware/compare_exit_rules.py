#!/usr/bin/env python3
"""Differential check of the C ExitView validity-rule port against native ARM.

Inputs are the identifiers of compare_exit_model (saved HUD dictionary plus
generated layouts) that the model port decodes, under each reachable rule
type and the stock general-then-reduced sequence, with the identifier encoded
after each stage. Native results come from emulate_p5092_exit_rules.run; port
results from the tests/exit_rules_dump driver. Local saved firmware only, no
HU connection.
"""
import argparse
from concurrent.futures import ProcessPoolExecutor
import json
from pathlib import Path
import subprocess
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.compare_exit_model import identifiers
from tools.firmware.emulate_p5092_exit_rules import PATHFINDER_SHA256, check, rulesets, run
from tools.firmware.inspect_p5092_wireless_path import SavedELF

RULE_TYPES = (0, 1)  # general, reduced: the types 0x3FB670/0x3FBC28 request
# Stage sequences compared: each type alone, and the stock order (general,
# then reduced on the same model).
SEQUENCES = ((0,), (1,), (0, 1))
NUMBER_ORDER = ('numberOfLanesExitRoad', 'numberOfLanesOtherRoad', 'numberOfLanesTotal',
                'numberOfEntranceLanes', 'numberForkOuterExitRoad', 'numberForkMiddleExitRoad',
                'numberForkInnerExitRoad', 'numberForkOuterOtherRoad', 'numberForkMiddleOtherRoad',
                'numberForkInnerOtherRoad', 'numberMergeOuterExitRoad', 'numberMergeMiddleExitRoad',
                'numberMergeInnerExitRoad', 'numberMergeOuterOtherRoad', 'numberMergeMiddleOtherRoad',
                'numberMergeInnerOtherRoad')
BOOL_ORDER = ('middleLaneSplitAllowed', 'isLinkAllowed', 'sideRoadMain', 'sideRoadExit',
              'recommendedLanes', 'HOVLanesAllowed')


def xml_table(path):
    """cp_exit_rules_table as the dump prints it, from the saved XML. The
    port embeds only the rule types reachable while complete lane reduction
    is off."""
    sets, complete = rulesets(path)
    if complete:
        raise ValueError('useCompleteLaneReduction set: minimal rules reachable')
    return [dict(key=list(key), numbers=[s['numbers'][n] for n in NUMBER_ORDER],
                 bools=[int(s['bools'][n]) for n in BOOL_ORDER], combinations=s['combinations'])
            for key, s in sorted(sets.items()) if key[0] in RULE_TYPES]


_STATE = None


def _native(args):
    global _STATE
    library, xml, identifier, rule_types = args
    if _STATE is None:
        elf = SavedELF(library, PATHFINDER_SHA256)
        check(elf)
        _STATE = elf, rulesets(xml)
    try:
        return run(_STATE[0], _STATE[1], identifier, rule_types)
    except Exception as error:  # emulator refusal is a comparison result
        return dict(identifier=identifier, rule_types=list(rule_types),
                    error=type(error).__name__ + ': ' + str(error))


def native(library, xml, cases, cache, jobs):
    known = {}
    if cache and cache.exists():
        for line in cache.read_text().splitlines():
            row = json.loads(line)
            known[(row['identifier'], tuple(row['rule_types']))] = row
    missing = [c for c in cases if c not in known]
    if missing:
        with ProcessPoolExecutor(jobs) as pool:
            args = [(library, xml, i, t) for i, t in missing]
            for index, row in enumerate(pool.map(_native, args, chunksize=16)):
                known[(row['identifier'], tuple(row['rule_types']))] = row
                if cache:
                    with cache.open('a') as out:
                        out.write(json.dumps(row) + '\n')
                if (index + 1) % 500 == 0:
                    print('native', index + 1, '/', len(missing), flush=True)
    return [known[c] for c in cases]


def port(dump, cases):
    text = subprocess.run([str(dump)], input=''.join('%s %s\n' % (','.join(map(str, t)), i) for i, t in cases),
                          text=True, capture_output=True, check=True).stdout
    return [json.loads(line) for line in text.splitlines()]


def normalized(row):
    if 'error' in row or row['decoded'] != 1:
        return row
    stages = [dict(result=s['leg_results'][0] if 'leg_results' in s else s['result'],
                   encoded=s['encoded']) for s in row['stages']]
    return dict(identifier=row['identifier'], rule_types=row['rule_types'], stages=stages, legs=row['legs'])


def decoded(dump, values):
    rows = port(dump, [(v, SEQUENCES[0]) for v in values])
    return [r['identifier'] for r in rows if r['decoded'] == 1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('library', type=Path)
    parser.add_argument('xml', type=Path, help='saved validityrules.xml')
    parser.add_argument('hud', type=Path)
    parser.add_argument('dump', type=Path, help='built tests/exit_rules_dump')
    parser.add_argument('--generated', type=int, default=6000)
    parser.add_argument('--seed', type=int, default=5092)
    parser.add_argument('--cache', type=Path)
    parser.add_argument('--jobs', type=int, default=8)
    parser.add_argument('--fixture', type=Path, help='write the compared native results')
    parser.add_argument('--table-fixture', type=Path, help='write the rule table read from the XML')
    args = parser.parse_args()
    table = [json.loads(line) for line in subprocess.run(
        [str(args.dump)], input='table\n', text=True, capture_output=True, check=True).stdout.splitlines()]
    if table != xml_table(args.xml):
        raise SystemExit('embedded rule table differs from the saved XML')
    if args.table_fixture:
        args.table_fixture.write_text(''.join(json.dumps(row) + '\n' for row in table))
    values = decoded(args.dump, identifiers(args.hud, args.generated, args.seed))
    cases = [(v, t) for v in values for t in SEQUENCES]
    expected = [normalized(r) for r in native(args.library, args.xml, cases, args.cache, args.jobs)]
    actual = [normalized(r) for r in port(args.dump, cases)]
    refused = [e for e in expected if 'error' in e]
    compared = [(e, a) for e, a in zip(expected, actual) if 'error' not in e]
    mismatches = [(e, a) for e, a in compared if e != a]
    changed = sum(1 for e, a in compared if any(s['result'] == 11 for s in e.get('stages', ())))
    print('cases', len(cases), 'compared', len(compared), 'native refusals', len(refused),
          'link mismatches', changed, 'mismatches', len(mismatches))
    for e, a in mismatches[:5]:
        print('native', json.dumps(e))
        print('port  ', json.dumps(a))
    for e in refused[:3]:
        print('refused', json.dumps(e))
    if args.fixture:
        chosen = select(compared)
        args.fixture.write_text(''.join(json.dumps(e) + '\n' for e in chosen))
        print('fixture cases', len(chosen))
    sys.exit(1 if mismatches else 0)


SIDE_ROAD_BITS = 0x06  # header bits A26378 may clear
RECORD_BUCKET = 12


def features(e):
    kind = tuple(e['rule_types'])
    found = {('result', kind, s['result']) for s in e['stages']}
    found.add(('linked token', kind, any(len(t) == 6 for s in e['stages'] for t in s['encoded'].split('-'))))
    found.add(('empty token', kind, any('--' in s['encoded'] for s in e['stages'])))
    for k, leg in enumerate(e['legs']):
        found.update({('directions', kind, k, tuple(leg['directions'])),
                      ('side roads', kind, k, leg['header'] & SIDE_ROAD_BITS),
                      ('records', kind, k, min(len(leg['records']), RECORD_BUCKET)),
                      ('route cleared', kind, k, leg['route'] == -1),
                      ('extras', kind, k, bool(leg['extras']))})
    return found


FIXTURE_COVERAGE = 1  # cases per observed feature, where available


def select(compared):
    """Greedy set of cases covering every observed feature, shortest first."""
    pool = sorted((e for e, _ in compared), key=lambda e: len(e['identifier']))
    found = [features(e) for e in pool]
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


if __name__ == '__main__':
    main()
