#!/usr/bin/env python3
"""Independent trace checker. Raises on invariant or transaction-order failure."""
import csv
import gzip
import re
from collections import defaultdict
from pathlib import Path


def rows(path):
    path = Path(path)
    if not path.exists() and path.with_name(path.name + '.gz').exists():
        path = path.with_name(path.name + '.gz')
    opener = gzip.open if path.suffix == '.gz' else open
    with opener(path, 'rt', newline='') as stream:
        return list(csv.DictReader(stream))


def audit(prefix, partition_roster_grace_ms=0):
    prefix = str(prefix)
    summary = rows(prefix+'-summary.csv')[0]
    violations = []
    for key in ('unsafe_state', 'overlap', 'false_success'):
        if int(summary[key]):
            violations.append(f'{key}={summary[key]}')
    states = rows(prefix+'-state.csv')
    grouped = defaultdict(list)
    for row in states:
        grouped[int(row['time_ms'])].append(row)
    partition_roster_since = {}
    active_missing_since = {}
    for time, frame in sorted(grouped.items()):
        rosters = defaultdict(list)
        for row in frame:
            node = int(row['robot_id'])
            for member in filter(None, row['roster'].split('|')):
                rosters[int(member)].append(node)
        for row in frame:
            node, role, go = (int(row[k]) for k in ('robot_id', 'role', 'go'))
            owners = rosters[node]
            if len(owners) > 1:
                violations.append(f'{time}: robot {node} duplicate roster {owners}')
            if role in (0, 1) and owners != [go]:
                if role == 0 and not owners and partition_roster_grace_ms:
                    active_missing_since.setdefault(node, time)
                    if time - active_missing_since[node] > partition_roster_grace_ms:
                        violations.append(f'{time}: robot {node} active owner {go}, roster {owners}')
                else:
                    violations.append(f'{time}: robot {node} active owner {go}, roster {owners}')
            else:
                active_missing_since.pop(node, None)
            if role == 3 and owners:
                partition_roster_since.setdefault(node, time)
                if time - partition_roster_since[node] > partition_roster_grace_ms:
                    violations.append(f'{time}: partitioned robot {node} in roster {owners}')
            else:
                partition_roster_since.pop(node, None)
    events = rows(prefix+'-events.csv')
    recovery_verified = {(int(e['time_ms']), int(e['node'])) for e in events
                         if e['event'] == 'RECOVERY_APP_VERIFIED'}
    pongs={(int(p['time_ms']),int(p['to']),int(p['from']))
           for p in rows(prefix+'-packets.csv') if p['event']=='RX' and
           p['plane']=='data' and p['type']=='PONG'}
    permit, admission, reservation, detach = {}, {}, {}, {}
    move_epoch = {}
    for row in events:
        t, node, peer, kind = int(row['time_ms']), int(row['node']), int(row['peer']), row['event']
        if kind == 'ADMISSION_GRANT':
            admission[peer] = t
        elif kind == 'U3_TARGET_RESERVE':
            reservation[peer] = t
        elif kind == 'U4_PERMIT':
            if reservation.get(peer, -1) > t or peer not in reservation:
                violations.append(f'{t}: U4 permit robot {peer} without target reservation')
            permit[peer] = t
        elif kind in ('MOVE_PERMIT', 'MINIMAL_IDLE_PERMIT'):
            if admission.get(peer, -1) > t or peer not in admission:
                violations.append(f'{t}: permit robot {peer} without admission')
            permit[peer] = t
        elif kind == 'DETACH':
            if permit.get(node, -1) > t or node not in permit:
                violations.append(f'{t}: detach robot {node} without permit')
            detach[node] = t
        elif kind == 'GO_DETACH':
            detach[node] = t
        elif kind == 'APP_VERIFY':
            if (detach.get(node, -1) > t or node not in detach) and \
                    (t, node) not in recovery_verified:
                violations.append(f'{t}: APP_VERIFY robot {node} without detach')
            if (t,node,peer) not in pongs:
                violations.append(f'{t}: APP_VERIFY robot {node} without received PONG')
            detach.pop(node, None)
        elif kind == 'MOVE_EPOCH_BEGIN':
            match=re.search(r'move_epoch=(\d+)',row['detail'])
            if match:
                epoch=int(match.group(1))
                if epoch<=move_epoch.get(node,0):
                    violations.append(f'{t}: non-increasing move_epoch robot {node}')
                move_epoch[node]=epoch
    if int(summary['timely_bytes']) > int(summary['offered_bytes']):
        violations.append('timely bytes exceeds offered bytes')
    if int(summary['acked_bytes']) > int(summary['offered_bytes']):
        violations.append('ACKed bytes exceeds offered bytes')
    return {'violations': violations[:100], 'violation_count': len(violations),
            'state_frames': len(grouped), 'events': len(events),
            'partitions': sum(e['event'] == 'PARTITIONED' for e in events),
            'summary': summary}
