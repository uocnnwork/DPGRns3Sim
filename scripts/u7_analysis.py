#!/usr/bin/env python3
"""Extend the Phase-D audit with U7 per-demand lifecycle and conditional KPIs."""
import argparse
import csv
import json
import statistics
from collections import Counter, defaultdict
from pathlib import Path

from phase_d_audit import audit, rows


STAGES = (
    'JOB_RELEASE', 'U2_OFFER_READY', 'U3_REQUEST_TX', 'U3_REQUEST_RX',
    'U3_RESPONSE_ACCEPT', 'U3_ACCEPTED', 'U5_CUSTODY_START',
    'U5_CUSTODY_COMPLETE', 'U5_CUSTODY_ACK', 'U4_FREEZE', 'U4_PERMIT',
    'DETACH', 'U4_JOIN', 'U4_APP_VERIFIED', 'U5_DELIVERY_START',
    'DATA_DELIVERED', 'U5_DEST_COMPLETE', 'APP_ACK',
)
IMAGE_TYPES = ('C5U', 'C5F', 'C5D', 'C5T')


def detail_map(detail):
    return dict(part.split('=', 1) for part in detail.split(';') if '=' in part)


def percentile(values, fraction):
    if not values:
        return None
    values = sorted(values)
    return values[max(0, -(-len(values) * int(fraction * 100) // 100) - 1)]


def first_time(events, name):
    times = [int(row['time_ms']) for row in events if row['event'] == name]
    return min(times) if times else None


def duration(events, start, end):
    a, b = first_time(events, start), first_time(events, end)
    return b-a if a is not None and b is not None and b >= a else None


def analyse(prefix, birth_map=None):
    prefix = str(prefix)
    events, packets, jobs = (rows(prefix + suffix) for suffix in
                            ('-events.csv', '-packets.csv', '-jobs.csv'))
    summary = rows(prefix + '-summary.csv')[0]
    # A disconnected client can remain in the old GO's roster until its
    # membership lease expires. Flag persistence, not the bounded transition.
    base = audit(prefix, partition_roster_grace_ms=3000)
    violations = list(base['violations'])
    warnings = []
    job_by_id = {int(j['job_id']): j for j in jobs}
    evidence = defaultdict(list)
    lifecycle = []
    for event in events:
        fields = detail_map(event['detail'])
        raw_id = fields.get('demand', fields.get('job'))
        if raw_id is None:
            continue
        try:
            demand = int(raw_id)
        except ValueError:
            continue
        if demand not in job_by_id:
            continue
        evidence[demand].append(event)
        lifecycle.append({
            'time_ms': event['time_ms'], 'demand_id': demand,
            'transaction_id': fields.get('txn', ''),
            'event': event['event'], 'node': event['node'],
            'peer': event['peer'], 'detail': event['detail'],
        })
    accepted = {}
    accepted_history = defaultdict(list)
    for demand, history in evidence.items():
        choices = [e for e in history if e['event'] == 'U3_ACCEPTED']
        if choices:
            accepted[demand] = choices[-1]
            accepted_history[demand] = choices

    # Match an accepted transaction to its destination GO and moving robot.
    moves = {}
    move_history = defaultdict(list)
    for demand, choices in accepted_history.items():
        for event in choices:
            fields = detail_map(event['detail'])
            reservation = fields.get('reservation', '').split('-')
            if len(reservation) != 3:
                violations.append(f'demand {demand}: malformed reservation')
                continue
            move = {
                'accepted_at': int(event['time_ms']),
                'case': int(fields['case']), 'txn': int(fields['txn']),
                'old_go': int(event['node']), 'new_go': int(reservation[0]),
                'mover': int(event['peer']),
            }
            move_history[demand].append(move)
            moves[demand] = move
    app_acks = defaultdict(list)
    delivered = defaultdict(list)
    for demand, history in evidence.items():
        app_acks[demand] = [e for e in history if e['event'] == 'APP_ACK']
        delivered[demand] = [e for e in history if e['event'] in
                             ('DATA_DELIVERED', 'U5_DEST_COMPLETE')]
    for demand, job in job_by_id.items():
        receive_time = int(job['received_at_ms'])
        if receive_time >= 0 and not any(
                int(e['time_ms']) == receive_time and int(e['node']) == int(job['dst'])
                for e in delivered[demand]):
            violations.append(f'demand {demand}: receive timestamp without destination completion')
        ack_time = int(job['acked_at_ms'])
        acks = app_acks[demand]
        if ack_time >= 0:
            if len(acks) != 1 or int(acks[0]['time_ms']) != ack_time:
                violations.append(f'demand {demand}: job ACK/event mismatch')
            expected = 'U5_DEST_COMPLETE' if moves.get(demand, {}).get('case') == 4 \
                else 'DATA_DELIVERED'
            if not any(e['event'] == expected and int(e['time_ms']) <= ack_time
                       and int(e['node']) == int(job['dst'])
                       for e in delivered[demand]):
                violations.append(f'demand {demand}: ACK without destination {expected}')
        elif acks:
            violations.append(f'demand {demand}: APP_ACK event without job ACK')
        move = moves.get(demand)
        if not move:
            continue
        h = evidence[demand]
        if not any(e['event'] == 'U3_TARGET_RESERVE' and
                   detail_map(e['detail']).get('txn') == str(move['txn']) for e in h):
            violations.append(f'demand {demand}: ACCEPT without target reservation')
        detaches = [e for e in h if e['event'] == 'DETACH' and
                    detail_map(e['detail']).get('txn') == str(move['txn'])]
        if detaches:
            permit = first_time(h, 'U4_PERMIT')
            if permit is None or permit > int(detaches[0]['time_ms']):
                violations.append(f'demand {demand}: detach before permit')
            if move['case'] == 4:
                custody = first_time(h, 'U5_CUSTODY_ACK')
                if custody is None or custody > int(detaches[0]['time_ms']):
                    violations.append(f'demand {demand}: relay detach before custody ACK')

    image_wire = Counter()
    strict_image_ids = any(e['event'] == 'U7_SD_WIRE' for e in events)
    for packet in packets:
        if packet['event'] not in ('TX', 'RX') or packet['type'] not in IMAGE_TYPES:
            continue
        try:
            demand = int(packet['msg_id'])
        except ValueError:
            continue
        if demand < 0 and not strict_image_ids:
            continue
        # One demand may be retried with a different relay after HOLD. A
        # packet belongs to the accepted transaction active when it was sent,
        # not necessarily the final accepted transaction for that demand.
        packet_time = int(packet['time_ms'])
        move = next((candidate for candidate in reversed(move_history[demand])
                     if candidate['accepted_at'] <= packet_time), None)
        if not move or move['case'] != 4:
            violations.append(f"{packet['time_ms']}: image packet without case-4 demand {demand}")
            continue
        job = job_by_id[demand]
        expected = {
            'C5U': (int(job['src']), move['old_go']),
            'C5F': (move['old_go'], move['mover']),
            'C5D': (move['mover'], move['new_go']),
            'C5T': (move['new_go'], int(job['dst'])),
        }[packet['type']]
        actual = (int(packet['from']), int(packet['to']))
        if actual != expected or actual[0] == actual[1] or (
                actual[0] in (move['old_go'], move['new_go']) and
                actual[1] in (move['old_go'], move['new_go'])):
            violations.append(f"{packet['time_ms']}: forbidden {packet['type']} "
                              f"edge {actual}, expected {expected}")
        if packet['event'] == 'TX':
            image_wire[(demand, packet['type'])] += int(packet['bytes'])

    # Decode full SD payload evidence and check that it is an actual protocol
    # wire image, not only a count/size claim in an event.
    sd_attempted = {(p['time_ms'], p['from'], p['to'], p['type'], p['bytes'])
                    for p in packets if p['event'] in ('SD_SCHEDULED', 'DROP')}
    sd_attempted_later = defaultdict(list)
    for at, sender, receiver, kind, byte_count in sd_attempted:
        sd_attempted_later[(sender, receiver, kind, byte_count)].append(int(at))
    for event in events:
        if event['event'] != 'U7_SD_WIRE':
            continue
        fields = detail_map(event['detail'])
        try:
            wire = bytes.fromhex(fields['hex']).decode('utf-8')
            if len(wire.encode()) != int(fields['bytes']) or \
                    not wire.startswith(fields['kind'] + '|'):
                raise ValueError('type or size mismatch')
            if (event['time_ms'], event['node'], event['peer'],
                    fields['kind'], fields['bytes']) not in sd_attempted and \
                    not any(int(event['time_ms']) <= at <= int(event['time_ms']) + 120000
                            for at in sd_attempted_later[(event['node'], event['peer'],
                                                          fields['kind'], fields['bytes'])]):
                # A test delay can defer the actual Send after this serialization
                # log, even past the trace end. Keep this as provenance warning.
                warnings.append(f"{event['time_ms']}: SD serialized before packet attempt")
        except (KeyError, ValueError, UnicodeDecodeError) as exc:
            violations.append(f"{event['time_ms']}: bad SD wire evidence: {exc}")

    for event in events:
        if event['event'] != 'U6_COVERAGE_START':
            continue
        go, time = int(event['node']), int(event['time_ms'])
        for demand, history in evidence.items():
            for reserve in history:
                if reserve['event'] != 'U3_TARGET_RESERVE' or int(reserve['node']) != go:
                    continue
                start = int(reserve['time_ms'])
                fields = detail_map(reserve['detail'])
                txn = fields.get('txn')
                mover = reserve['peer']
                # The admission lock ends at its lease or explicit release.
                # APP_VERIFY uses U6_INBOUND_RELEASE; lease/epoch failure uses
                # U3_TARGET_RESERVE_RELEASE. Image transfer has a separate
                # U6/local-transfer lock and may coexist with an unrelated
                # coverage move after the admission has been released.
                end = int(fields.get('lease_ms', job_by_id[demand]['deadline_ms']))
                for release in history:
                    if (release['event'] not in ('U3_TARGET_RESERVE_RELEASE',
                                                'U6_INBOUND_RELEASE') or
                            int(release['node']) != go or release['peer'] != mover or
                            int(release['time_ms']) < start):
                        continue
                    if (release['event'] == 'U6_INBOUND_RELEASE' and
                            detail_map(release['detail']).get('txn') != txn):
                        continue
                    end = min(end, int(release['time_ms']))
                if start <= time < end:
                    violations.append(f'{time}: coverage at GO {go} conflicts with demand {demand}')

    birth_map = {int(k): int(v) for k, v in (birth_map or {}).items()}
    detailed = []
    for demand, job in sorted(job_by_id.items()):
        history = evidence[demand]
        release, deadline, ack = (int(job[k]) for k in
                                  ('release_ms', 'deadline_ms', 'acked_at_ms'))
        birth = birth_map.get(demand, release)
        if birth > release:
            violations.append(f'demand {demand}: birth after blob-ready release')
        move = moves.get(demand, {})
        # Retries can reuse a demand_id. Phase durations after ACCEPT must be
        # measured on the accepted transaction only, not on an earlier try.
        selected = [e for e in history if not move or
                    detail_map(e['detail']).get('txn') == str(move['txn']) or
                    e['event'] in ('JOB_RELEASE', 'U2_OFFER_READY',
                                   'DATA_DELIVERED')]
        status = 'timely' if 0 <= ack <= deadline else 'late' if ack >= 0 else \
            'censored' if int(summary['seconds'])*1000 < deadline else 'failed'
        phases = {name.lower() + '_ms': first_time(selected, name) for name in STAGES}
        detailed.append({
            'demand_id': demand, 'src': int(job['src']), 'dst': int(job['dst']),
            'bytes': int(job['bytes']), 'birth_ms': birth, 'ready_ms': release,
            'deadline_ms': deadline, 'destination_ack_ms': ack,
            'status': status, 'case': move.get('case', 0),
            'transaction_id': move.get('txn'), 'mover': move.get('mover'),
            'relay': move.get('mover') if move.get('case') == 4 else None,
            'birth_to_destination_ack_ms': ack-birth if ack >= 0 else None,
            'ready_to_destination_ack_ms': ack-release if ack >= 0 else None,
            'sd_offer_to_accept_ms': duration(selected, 'U2_OFFER_READY', 'U3_ACCEPTED'),
            'accept_to_permit_ms': duration(selected, 'U3_ACCEPTED', 'U4_PERMIT'),
            'permit_to_detach_ms': duration(selected, 'U4_PERMIT', 'DETACH'),
            'detach_to_join_ms': duration(selected, 'DETACH', 'U4_JOIN'),
            'join_to_verify_ms': duration(selected, 'U4_JOIN', 'U4_APP_VERIFIED'),
            'verify_to_destination_ack_ms': duration(selected, 'U4_APP_VERIFIED', 'APP_ACK'),
            'custody_start_to_ack_ms': duration(selected, 'U5_CUSTODY_START', 'U5_CUSTODY_ACK'),
            'relay_delivery_to_ack_ms': duration(selected, 'U5_DELIVERY_START', 'APP_ACK'),
            'custody_wire_tx_bytes': image_wire[(demand, 'C5U')] + image_wire[(demand, 'C5F')],
            'delivery_wire_tx_bytes': image_wire[(demand, 'C5D')] + image_wire[(demand, 'C5T')],
            'phase_times_ms': phases,
        })
    timely = [j for j in detailed if j['status'] == 'timely']
    offered_bytes = sum(j['bytes'] for j in detailed)
    traffic = Counter()
    for packet in packets:
        if (packet['event'] == 'TX' and packet['type'] in
                ('GS', 'TRANSFER_REQUEST', 'TRANSFER_RESPONSE')):
            traffic[packet['type'] + '_tx'] += 1
            traffic[packet['type'] + '_bytes'] += int(packet['bytes'])
    def delay_stats(key, subset):
        values = [j[key] for j in subset if j[key] is not None]
        return {'p50_ms': statistics.median(values) if values else None,
                'p95_ms': percentile(values, .95), 'n': len(values)}
    cases = {}
    for case in (0, 2, 3, 4):
        subset = [j for j in detailed if j['case'] == case]
        cases[str(case)] = {'jobs': len(subset),
                           'timely_jobs': sum(j['status'] == 'timely' for j in subset),
                           'failed_or_censored': sum(j['status'] in ('failed', 'censored')
                                                     for j in subset)}
    phase_keys = ('sd_offer_to_accept_ms', 'accept_to_permit_ms',
                  'permit_to_detach_ms', 'detach_to_join_ms',
                  'join_to_verify_ms', 'verify_to_destination_ack_ms',
                  'custody_start_to_ack_ms', 'relay_delivery_to_ack_ms')
    metrics = {
        'schema': 'dpgr-u7-metrics-v1',
        'birth_basis': 'provided_birth_map' if birth_map else 'release_as_birth_proxy',
        'jobs': len(detailed), 'offered_bytes': offered_bytes,
        'timely_jobs': len(timely),
        'timely_job_fraction': len(timely)/len(detailed) if detailed else None,
        'timely_bytes': sum(j['bytes'] for j in timely),
        'timely_byte_fraction': sum(j['bytes'] for j in timely)/offered_bytes
            if offered_bytes else None,
        'late_jobs': sum(j['status'] == 'late' for j in detailed),
        'failed_jobs': sum(j['status'] == 'failed' for j in detailed),
        'censored_jobs': sum(j['status'] == 'censored' for j in detailed),
        'birth_to_destination_ack': delay_stats('birth_to_destination_ack_ms', timely),
        'ready_to_destination_ack': delay_stats('ready_to_destination_ack_ms', timely),
        'phase_duration_on_timely_jobs': {
            key: delay_stats(key, timely) for key in phase_keys},
        'case': cases, 'sd': dict(traffic),
        'image': {'custody_wire_tx_bytes': sum(j['custody_wire_tx_bytes'] for j in detailed),
                  'delivery_wire_tx_bytes': sum(j['delivery_wire_tx_bytes'] for j in detailed)},
    }
    return {'audit': {'violations': violations[:100], 'warnings': warnings[:100],
                      'violation_count': len(violations),
                      'warning_count': len(warnings),
                      'legacy_violation_count': base['violation_count']},
            'metrics': metrics, 'jobs': detailed, 'lifecycle': lifecycle}


def write_analysis(prefix, output=None, birth_map=None):
    result = analyse(prefix, birth_map)
    output = Path(output or str(prefix) + '-u7')
    output.parent.mkdir(parents=True, exist_ok=True)
    (Path(str(output) + '-audit.json')).write_text(
        json.dumps(result['audit'], indent=2) + '\n')
    (Path(str(output) + '-metrics.json')).write_text(
        json.dumps(result['metrics'], indent=2) + '\n')
    (Path(str(output) + '-jobs.json')).write_text(
        json.dumps(result['jobs'], indent=2) + '\n')
    with Path(str(output) + '-lifecycle.csv').open('w', newline='') as stream:
        columns = ('time_ms', 'demand_id', 'transaction_id', 'event', 'node',
                   'peer', 'detail')
        writer = csv.DictWriter(stream, fieldnames=columns)
        writer.writeheader()
        writer.writerows(result['lifecycle'])
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('prefix', type=Path)
    parser.add_argument('--out', type=Path, help='output prefix; default <prefix>-u7')
    parser.add_argument('--birth-map', type=Path,
                        help='JSON mapping demand_id to true birth_ms; otherwise release is proxy')
    args = parser.parse_args()
    birth = json.loads(args.birth_map.read_text()) if args.birth_map else None
    result = write_analysis(args.prefix, args.out, birth)
    print(json.dumps({'audit': result['audit'], 'metrics': result['metrics']}, indent=2))
    if result['audit']['violation_count']:
        raise SystemExit(1)


if __name__ == '__main__':
    main()
