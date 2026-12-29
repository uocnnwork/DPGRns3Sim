#!/usr/bin/env python3
"""Run U8 on frozen N4 inputs or generate an exploratory robot-owned workload."""
import argparse
import gzip
import json
import subprocess
import sys
from pathlib import Path

from run_n4 import (EXE, HERE, MANIFEST, PROFILE, default_arena_m, digest,
                    generate_inputs, rows, summarize)
from u8_shared import expected_pairs, source_hashes

ROOT = HERE.parents[1]
POLICIES = {
    'new_full': {},
    'no_dst_move': {'u8AllowDstMove': 0},
    'no_carry_relay': {'u8AllowCarryRelay': 0},
}
TRACE_PARTS = ('events', 'packets', 'motion', 'state', 'series', 'robots')


def base_flags(profile):
    join = round(profile['parameters']['detach_to_membership_s']['estimate'] * 1000)
    return {
        'threePiDirect': 1, 'phaseB': 1, 'phaseC': 1,
        'minimalIdleMove': 1, 'n4Workload': 1,
        'relayControl': 0, 'relayData': 0, 'radioRangeM': 22,
        'sdOneWayMs': round(profile['parameters']['sd_rtt_s']['estimate'] * 500),
        'joinMs': join, 'joinMinMs': join, 'joinP10Ms': join,
        'joinMedianMs': join, 'joinP90Ms': join,
        'dataGoodputKbps': profile['parameters']['blob_goodput_kbps']['estimate'],
        'sdSuccessPct': 95, 'formationMs': 174, 'maxWaitMs': 12000,
        'clockGuardMs': 1000, 'horizonMs': 60000,
        'demandOnly': 0, 'fixedCluster': 0, 'eventAudit': 1,
        'u1Snapshot': 1, 'u2Candidates': 1, 'u3Transfer': 1,
        'u4Execute': 1, 'u5Relay': 1, 'u6Arbiter': 1,
    }


def run_one(out_root, n, seed, policy, *, resume=False, extra=None,
            policy_flags=None, demand_interval_s=(190, 250), arena_m=None,
            mobility_speed_mps=(0.15, 0.25), demand_lifetime_s=180):
    assert policy in POLICIES or policy_flags is not None
    arena_m = tuple(default_arena_m(n) if arena_m is None else arena_m)
    output = out_root / f'n{n}_s{seed}' / policy
    output.mkdir(parents=True, exist_ok=True)
    old = ROOT / 'calibration/three_pi/evidence_n4_sim' / f'n{n}_s{seed}'
    baseline_path = old / 'dpgr_direct_minimal_idle_role_on/report.json'
    frozen = (n, seed) in set(expected_pairs((n,), (seed,))) and \
        tuple(demand_interval_s) == (190, 250) and \
        demand_lifetime_s == 180 and \
        tuple(mobility_speed_mps) == (0.15, 0.25) and \
        arena_m == default_arena_m(n)
    if frozen:
        assert baseline_path.exists(), baseline_path
        baseline = json.loads(baseline_path.read_text())
        input_dir = old / 'input'
    else:
        baseline = None
        input_dir = out_root / f'n{n}_s{seed}' / 'input'
        generate_inputs(input_dir, n, seed, json.loads(MANIFEST.read_text()),
                        demand_interval_s=demand_interval_s, arena_m=arena_m,
                        mobility_speed_mps=mobility_speed_mps,
                        demand_lifetime_s=demand_lifetime_s)
    input_hash = {p.name: digest(p) for p in sorted(input_dir.glob('*.csv'))}
    if frozen:
        assert input_hash == baseline['provenance']['input_sha256'], (n, seed, 'N4 input changed')
        assert digest(PROFILE) == baseline['profile_sha256']
        assert digest(MANIFEST) == baseline['n0_sha256']
    profile = json.loads(PROFILE.read_text())
    flags = base_flags(profile)
    flags.update(POLICIES[policy] if policy_flags is None else policy_flags)
    if extra:
        flags.update(extra)
    prefix = output / 'run'
    report_path = output / 'report.json'
    binary_hash = digest(EXE)
    if resume and report_path.exists():
        previous = json.loads(report_path.read_text())
        if (previous.get('binary_sha256') == binary_hash and
                previous.get('input_sha256') == input_hash and
                previous.get('flags') == flags and
                previous.get('demand_interval_s', [190, 250]) == list(demand_interval_s) and
                previous.get('demand_lifetime_s', 180) == demand_lifetime_s and
                previous.get('mobility_speed_mps', [0.15, 0.25]) == list(mobility_speed_mps) and
                previous.get('arena_m', list(default_arena_m(n))) == list(arena_m) and
                previous.get('audit', {}).get('violation_count') == 0):
            print(n, seed, policy, 'REUSED', flush=True)
            return previous
    command = ([str(EXE), f'--input={input_dir}', f'--output={prefix}',
                f'--n={n}', '--seconds=900', f'--seed={seed}',
                '--policy=B5', f'--scenario=u8_{policy}'] +
               [f'--{key}={value}' for key, value in flags.items()])
    with (output / 'stdout.txt').open('w') as stream:
        subprocess.run(command, check=True, stdout=stream, stderr=subprocess.STDOUT)
    sys.path.insert(0, str(ROOT / 'scripts'))
    from u7_analysis import write_analysis
    analysis = write_analysis(prefix)
    result = summarize(prefix, policy, radio_range_m=flags['radioRangeM'])
    event_audit = rows(Path(str(prefix) + '-violations.csv'))
    assert analysis['audit']['violation_count'] == 0, (n, seed, policy, analysis['audit'])
    assert not event_audit, (n, seed, policy, 'event audit', len(event_audit))
    assert all(v == 0 for v in result['gate'].values()), (n, seed, policy, result['gate'])
    if frozen:
        assert result['jobs'] == baseline['result']['jobs']
    report = {
        'schema': 'dpgr-u8-run-v1', 'n': n, 'seed': seed, 'policy': policy,
        'demand_interval_s': list(demand_interval_s),
        'demand_lifetime_s': demand_lifetime_s,
        'mobility_speed_mps': list(mobility_speed_mps),
        'arena_m': list(arena_m),
        'flags': flags, 'command': command, 'result': result,
        'u7_metrics': analysis['metrics'], 'audit': analysis['audit'],
        'binary_sha256': binary_hash, 'source_sha256': source_hashes(ROOT),
        'profile_sha256': digest(PROFILE), 'n0_sha256': digest(MANIFEST),
        'input_sha256': input_hash,
        'input_kind': 'frozen_n4' if frozen else 'generated_exploratory',
        'comparison_note': ('Same frozen external input and Pi nominal profile; new binary/policy differs. Ratios use destination ACK by deadline; historical N4 control bytes are not the new SD model.'
                            if frozen else 'Exploratory seed; no frozen N4 paired baseline.'),
    }
    if frozen:
        report.update(old_n4_binary_sha256=baseline['binary_sha256'],
                      old_n4_report_sha256=digest(baseline_path),
                      old_n4_trace_sha256=baseline['result']['trace_sha256'])
    if flags.get('omitSourceImageAck'):
        report['received_jobs'] = sum(int(job['received_at_ms']) >= 0
                                      for job in rows(Path(str(prefix) + '-jobs.csv')))
        report['comparison_note'] = (
            'Source image ACK disabled. Use received_jobs or delivery_u9.json; '
            'the legacy ACK metrics are not comparable to U8. '
            + ('Frozen N4 input.' if frozen else 'Exploratory seed; no paired N4 baseline.'))
    report_path.write_text(json.dumps(report, indent=2) + '\n')
    for part in TRACE_PARTS:
        path = Path(str(prefix) + f'-{part}.csv')
        if path.exists():
            with path.open('rb') as source, gzip.open(str(path) + '.gz', 'wb', compresslevel=6) as target:
                while chunk := source.read(1024 * 1024):
                    target.write(chunk)
            path.unlink()
    print(n, seed, policy, report.get('received_jobs', result['timely_jobs']), result['jobs'],
          analysis['metrics']['sd'], flush=True)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path)
    parser.add_argument('--sizes', default='5,10,20')
    parser.add_argument('--seeds', default='101,102,103,104,105')
    parser.add_argument('--policies', default=','.join(POLICIES))
    parser.add_argument('--resume', action='store_true')
    parser.add_argument('--omit-source-image-ack', action='store_true',
                        help='omit image confirmation back to the source')
    args = parser.parse_args()
    if args.out is None:
        args.out = HERE / ('evidence_no_source_ack' if args.omit_source_image_ack
                          else 'evidence_u8_sim')
    if args.omit_source_image_ack and args.out.resolve() == HERE / 'evidence_u8_sim':
        parser.error('Choose a separate --out for runs without source image ACK')
    sizes = [int(x) for x in args.sizes.split(',')]
    seeds = [int(x) for x in args.seeds.split(',')]
    policies = args.policies.split(',')
    if not sizes or any(n not in (5, 10, 20) for n in sizes):
        parser.error('--sizes must contain 5, 10 or 20')
    if not seeds or any(seed < 0 for seed in seeds):
        parser.error('--seeds must contain non-negative integers')
    if not policies or any(p not in POLICIES for p in policies):
        parser.error('--policies contains an unknown policy')
    for n in sizes:
        for seed in seeds:
            for policy in policies:
                run_one(args.out, n, seed, policy, resume=args.resume,
                        extra={'omitSourceImageAck': 1} if args.omit_source_image_ack else None)


if __name__ == '__main__':
    main()
