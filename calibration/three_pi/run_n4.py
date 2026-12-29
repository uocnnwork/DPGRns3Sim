#!/usr/bin/env python3
"""N4 paired dynamic-network campaign. Inputs are robot-owned RNG stream realizations."""
import argparse
import csv
import hashlib
import json
import math
import random
import subprocess
from collections import Counter
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
NS3 = ROOT.parents[1]
EXE = NS3 / 'build/scratch/DPGR/p6/ns3.41-role_integrated_phase_a-default'
MANIFEST = HERE / 'n0_reference_experiment_v1.json'
PROFILE = HERE / 'fits/three_pi_direct_minimal_idle_v1.json'
POLICIES = ('dpgr_direct_minimal_idle_role_on', 'dpgr_direct_demand_only',
            'fixed_cluster_fixed_role')


def write_csv(path, header, rows):
    with path.open('w', newline='') as stream:
        writer = csv.writer(stream)
        writer.writerow(header)
        writer.writerows(rows)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def stream_rng(seed, node, kind):
    return random.Random(seed * 1000003 + node * 10007 + kind * 7919)


def default_arena_m(n):
    scale = math.sqrt(n / 5)
    return (28 * scale, 16 * scale)


MAX_GROUP_SIZE = 7  # Includes the GO.
INITIAL_GROUP_SIZE = 4  # Preserve the paired baseline's initial membership.


def generate_inputs(dest, n, seed, spec, demand_interval_s=(190, 250),
                    arena_m=None, mobility_speed_mps=(0.15, 0.25),
                    demand_lifetime_s=180):
    dest.mkdir(parents=True, exist_ok=True)
    ref = spec['reference']
    width, height = default_arena_m(n) if arena_m is None else arena_m
    go_count = 2 * n // 5
    if n == 5:
        # Preserve the reference layout and membership while resizing its arena.
        points = [(float(x) * width / 28, float(y) * height / 16)
                  for i in range(n)
                  for x, y in [ref['initial_positions_m'][str(i)]]]
        owners = [int(ref['initial_membership'][str(i)]) for i in range(n)]
    else:
        rng = random.Random(seed * 1000003 + 74121)
        points = []
        while len(points) < n:
            p = (rng.uniform(.5, width-.5), rng.uniform(.5, height-.5))
            if all(math.dist(p, q) >= .8 for q in points):
                points.append(p)
        owners = list(range(go_count))
        counts = Counter(owners)
        for i in range(go_count, n):
            eligible = [g for g in range(go_count) if counts[g] < INITIAL_GROUP_SIZE]
            g = min(eligible, key=lambda x: (math.dist(points[i], points[x]), x))
            owners.append(g)
            counts[g] += 1
    write_csv(dest/'initial_groups.csv', ('robot_id','go','role','capacity'),
              ((i, owners[i], int(i < go_count), MAX_GROUP_SIZE) for i in range(n)))
    write_csv(dest/'motion.csv', ('robot_id','time_ms','x','y'),
              ((i, 0, *points[i]) for i in range(n)))
    write_csv(dest/'capabilities.csv',
              ('robot_id','can_lead','max_go_capacity','resource'),
              ((i, 1, MAX_GROUP_SIZE, 80) for i in range(n)))

    goals = []
    for i in range(n):
        rng = stream_rng(seed, i, 1)
        t = 0.0
        pos = points[i]
        while t < 900:
            x, y = rng.uniform(.5, width-.5), rng.uniform(.5, height-.5)
            speed = rng.uniform(*mobility_speed_mps)
            travel = min(60.0, math.dist(pos, (x,y))/speed)
            if t + travel >= 900:
                break
            goals.append((i, round(t*1000), round(x, 5), round(y, 5),
                          round(speed, 6), round((t+60)*1000), 'GO'))
            distance = math.dist(pos, (x,y))
            fraction = min(1.0, travel*speed/distance) if distance else 1.0
            pos = (pos[0]+fraction*(x-pos[0]), pos[1]+fraction*(y-pos[1]))
            t += travel + rng.uniform(2,5)
    goals.sort(key=lambda row: (row[1], row[0]))
    write_csv(dest/'goals.csv',
              ('robot_id','time_ms','x','y','speed_mps','deadline_ms','action'), goals)

    jobs = []
    for i in range(n):
        rng = stream_rng(seed, i, 2)
        t = rng.uniform(65, 180)
        while t <= 700:
            dst = rng.randrange(n-1)
            if dst >= i:
                dst += 1
            jobs.append((i,dst,round(t*1000),round((t+demand_lifetime_s)*1000),51200,
                         rng.randrange(3)))
            t += rng.uniform(*demand_interval_s)
    jobs.sort(key=lambda row: (row[2],row[0]))
    write_csv(dest/'jobs.csv',
              ('job_id','src','dst','release_ms','deadline_ms','bytes','priority'),
              ((j,*row) for j,row in enumerate(jobs)))
    assert all(a[2]+round(demand_lifetime_s*1000) < b[2] for i in range(n)
               for a,b in zip([r for r in jobs if r[0]==i],
                              [r for r in jobs if r[0]==i][1:]))
    return {'go_count':go_count, 'arena_m':[width,height], 'jobs':len(jobs),
            'goals':len(goals), 'input_sha256':{p.name:digest(p) for p in dest.glob('*.csv')}}


def rows(path):
    with path.open(newline='') as stream:
        return list(csv.DictReader(stream))


def summarize(prefix, policy, radio_range_m=22):
    summary = rows(Path(str(prefix)+'-summary.csv'))[0]
    jobs = rows(Path(str(prefix)+'-jobs.csv'))
    events = rows(Path(str(prefix)+'-events.csv'))
    states = rows(Path(str(prefix)+'-state.csv'))
    packets = rows(Path(str(prefix)+'-packets.csv'))
    motion = rows(Path(str(prefix)+'-motion.csv'))
    counts = Counter(e['event'] for e in events)
    chosen = Counter(e['detail'].split(';')[0].removeprefix('chosen=')
                     for e in events if e['event']=='DECISION_ARBITER')
    moves = [e for e in events if e['event']=='APP_VERIFY']
    ontime = [j for j in jobs if int(j['acked_at_ms']) >= 0 and
              int(j['acked_at_ms']) <= int(j['deadline_ms'])]
    delays = [int(j['acked_at_ms'])-int(j['release_ms']) for j in ontime]
    covered = 0
    total_clients = 0
    solo_go_samples = 0
    motion_at = {}
    motion_index = 0
    initial_go_count = sum(s['role']=='1' for s in states[:int(summary['n'])])
    go_counts = []
    for k in range(0,len(states),int(summary['n'])):
        frame = states[k:k+int(summary['n'])]
        frame_time = int(frame[0]['time_ms'])
        while motion_index < len(motion) and int(motion[motion_index]['time_ms']) <= frame_time:
            m = motion[motion_index]
            motion_at[int(m['robot_id'])] = (float(m['actual_x']),float(m['actual_y']))
            motion_index += 1
        by_id = {int(s['robot_id']):s for s in frame}
        go_counts.append(sum(s['role']=='1' for s in frame))
        solo_go_samples += sum(s['role']=='1' and s['roster']==s['robot_id'] for s in frame)
        for s in frame:
            if s['role']!='0':
                continue
            total_clients += 1
            go = int(s['go'])
            if (go >= 0 and go in by_id and go in motion_at and
                    int(s['robot_id']) in motion_at):
                if math.dist(motion_at[int(s['robot_id'])], motion_at[go]) <= radio_range_m:
                    covered += 1
    sd_tx = sum(p['event']=='TX' and p['plane']=='control' and
                p['from']!=p['to'] and p['to']!='-1' for p in packets)
    return {'policy':policy,'jobs':len(jobs),'timely_jobs':len(ontime),
            'timely_ratio':len(ontime)/len(jobs) if jobs else None,
            'ack_delay_median_ms':sorted(delays)[len(delays)//2] if delays else None,
            'verified_moves':len(moves),'holds':int(summary['holds']),
            'go_initial':initial_go_count,'go_max':max(go_counts),
            'go_final':go_counts[-1], 'partition_ms':int(summary['partition_ms']),
            'solo_go_samples':solo_go_samples,
            'client_in_range_fraction':covered/total_clients if total_clients else None,
            'unserved_ms':int(summary['unserved_ms']),
            'control_tx':int(summary['control_tx']), 'control_bytes':int(summary['control_bytes']),
            'sd_unicast_tx_proxy':sd_tx,'arbiter':dict(chosen),
            'event_counts':dict(counts),
            'gate':{key:int(summary[key]) for key in ('unsafe_state','overlap','false_success')},
            'trace_sha256':{suffix:digest(Path(str(prefix)+suffix))
                            for suffix in ('-events.csv','-summary.csv','-jobs.csv','-state.csv')},
            'note':'Coverage is sampled 1-s geometric in-range; control TX is abstract ns-3, not GAS airtime.'}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--out',type=Path,default=HERE/'evidence_n4_sim')
    parser.add_argument('--stage',choices=('dev','eval5','scale','all'),default='all')
    parser.add_argument('--n',type=int,choices=(5,10,20))
    parser.add_argument('--seed',type=int)
    parser.add_argument('--resume',action='store_true',
                        help='reuse only a run with identical binary/profile/input hashes and safe gate')
    args = parser.parse_args()
    spec = json.loads(MANIFEST.read_text())
    profile = json.loads(PROFILE.read_text())
    stages = {'dev':[(5,s) for s in (11,12)],
              'eval5':[(5,s) for s in (101,102,103,104,105)],
              'scale':[(n,s) for n in (10,20) for s in (101,102,103)]}
    cases = ([(args.n,args.seed)] if args.n and args.seed is not None else
             sum((stages[s] for s in stages if args.stage in (s,'all')),[]))
    assert EXE.exists()
    args.out.mkdir(parents=True, exist_ok=True)
    for n,seed in cases:
        case = args.out/f'n{n}_s{seed}'
        inputs = case/'input'
        provenance = generate_inputs(inputs,n,seed,spec)
        for policy in POLICIES:
            out = case/policy
            out.mkdir(parents=True,exist_ok=True)
            prefix = out/'run'
            report_path=out/'report.json'
            if args.resume and report_path.exists():
                old=json.loads(report_path.read_text())
                if (old.get('binary_sha256')==digest(EXE) and
                    old.get('profile_sha256')==digest(PROFILE) and
                    old.get('n0_sha256')==digest(MANIFEST) and
                    old.get('provenance',{}).get('input_sha256')==
                    provenance['input_sha256'] and
                    set(old.get('result',{}).get('gate',{}))==
                    {'unsafe_state','overlap','false_success'} and
                    all(v==0 for v in old['result']['gate'].values())):
                    print(n,seed,policy,'REUSED',flush=True)
                    continue
            flags = {'threePiDirect':1,'phaseB':1,'phaseC':1,
                     'minimalIdleMove':1,'n4Workload':1,
                     'relayControl':0,'relayData':0,'radioRangeM':22,
                     'sdOneWayMs':round(profile['parameters']['sd_rtt_s']['estimate']*500),
                     # Conditional v3 nominal, not a fitted population tail.
                     'joinMs':round(profile['parameters']['detach_to_membership_s']['estimate']*1000),
                     'joinMinMs':round(profile['parameters']['detach_to_membership_s']['estimate']*1000),
                     'joinP10Ms':round(profile['parameters']['detach_to_membership_s']['estimate']*1000),
                     'joinMedianMs':round(profile['parameters']['detach_to_membership_s']['estimate']*1000),
                     'joinP90Ms':round(profile['parameters']['detach_to_membership_s']['estimate']*1000),
                     'dataGoodputKbps':profile['parameters']['blob_goodput_kbps']['estimate'],
                     'sdSuccessPct':95,'formationMs':174,'maxWaitMs':12000,
                     'clockGuardMs':1000,'horizonMs':60000,
                     'demandOnly':int(policy==POLICIES[1]),
                     'fixedCluster':int(policy==POLICIES[2]),
                     'eventAudit':1}
            cmd = ([str(EXE),f'--input={inputs}',f'--output={prefix}',
                   f'--n={n}','--seconds=900',f'--seed={seed}',
                   '--policy=B5',f'--scenario=n4_dynamic_{policy}']+
                   [f'--{k}={v}' for k,v in flags.items()])
            subprocess.run(cmd,check=True,stdout=(out/'stdout.txt').open('w'),
                           stderr=subprocess.STDOUT)
            result = summarize(prefix,policy)
            report_path.write_text(json.dumps({
                'result':result,'command':cmd,'binary_sha256':digest(EXE),
                'profile_sha256':digest(PROFILE),'n0_sha256':digest(MANIFEST),
                'provenance':provenance,
                'assumptions':{'sd_success_pct':'borrowed C5 95%, not estimated from v3',
                               'join_tail':'conditional v3 nominal only; N5 sensitivity pending',
                               'radio_range_m':'unmeasured 22m simulation geometry',
                               'formation_ms':'borrowed C5 nominal 174ms'}},indent=2)+'\n')
            print(n,seed,policy,result['timely_jobs'],result['jobs'],
                  result['verified_moves'],result['gate'],flush=True)


if __name__=='__main__':main()
