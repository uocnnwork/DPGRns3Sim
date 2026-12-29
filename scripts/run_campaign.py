#!/usr/bin/env python3
"""Run and plot a paired four-policy campaign with destination-complete metrics."""
import argparse
import csv
import gzip
import json
import math
import sys
from pathlib import Path

PROJECT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(PROJECT / 'calibration/three_pi'))

from run_u8 import run_one
from run_n4 import EXE, default_arena_m, digest, rows

POLICIES = {
    'dpgr': ('DPGR', '#00D800', {}),
    'demand_only': ('Chỉ nhu cầu', '#F01818', {'demandOnly': 1}),
    'coverage_only': ('Chỉ vùng phủ', '#FFE500', {'ablateDemand': 1}),
    'fixed': ('Cụm cố định', '#1976D2', {'fixedCluster': 1}),
}
METRICS = {
    'delivered_pct': ('DDR', '%'),
    'delivered_by_deadline_pct': ('TDR', '%'),
    'latency_median_s': ('MDL', 's'),
    'robot_disconnection_pct': ('ARDT', '%'),
}
METRIC_TITLES = {
    'DDR': 'Tỷ lệ giao dữ liệu thành công',
    'TDR': 'Tỷ lệ giao dữ liệu đúng hạn',
    'MDL': 'Trung vị độ trễ giao dữ liệu',
    'ARDT': 'Tỷ lệ thời gian mất kết nối TB mỗi robot',
}
METRIC_DEFINITIONS = {
    'DDR': 'Demand Delivery Ratio: tỷ lệ nhu cầu có dữ liệu đến đích đầy đủ',
    'TDR': 'Timely Delivery Ratio: tỷ lệ nhu cầu đến đích đầy đủ trong delivery_deadline_s giây từ lúc sinh; nhu cầu vẫn có thể được giao sau mốc này tới demand_lifetime_s',
    'MDL': 'Median Delivery Latency: trung vị thời gian từ thời điểm phát hành dữ liệu đến lúc đích nhận đủ, chỉ trên nhu cầu thành công',
    'ARDT': 'Average Robot Disconnection Time chuẩn hóa: 100 × tổng thời gian mất kết nối cộng theo từng robot / (số robot × tổng thời gian mô phỏng); đơn vị %. Gồm giai đoạn rời cụm, phân mảnh và Client ngoài vùng phủ GO',
}


def settings(path):
    config = json.loads(path.read_text())
    sizes = config['robots']
    if isinstance(sizes, int):
        sizes = [sizes]
    first, last = config['seed_start'], config['seed_end']
    selected = config['policies']
    if (not isinstance(sizes, list) or not sizes or
            len(sizes) != len(set(sizes)) or
            any(n not in (5, 10, 20) for n in sizes) or
            not isinstance(first, int) or not isinstance(last, int) or
            first < 0 or last < first):
        raise ValueError('robots phải là 5/10/20 hoặc danh sách không lặp; seed_start <= seed_end và không âm')
    if not selected or len(selected) != len(set(selected)) or any(p not in POLICIES for p in selected):
        raise ValueError('policies phải là danh sách không lặp từ: ' + ', '.join(POLICIES))
    if not isinstance(config['omit_source_image_ack'], bool):
        raise ValueError('omit_source_image_ack phải là true hoặc false')
    config.setdefault('radio_range_m', 22.0)
    config.setdefault('demand_interval_s', [190, 250])
    config.setdefault('demand_lifetime_s', 180)
    config.setdefault('delivery_deadline_s', 120)
    config.setdefault('mobility_speed_mps', [0.15, 0.25])
    config.setdefault('arena_m_by_robots', {str(n): list(default_arena_m(n))
                                            for n in (5, 10, 20)})
    radio_range = config['radio_range_m']
    interval = config['demand_interval_s']
    lifetime = config['demand_lifetime_s']
    deadline = config['delivery_deadline_s']
    speed = config['mobility_speed_mps']
    arenas = config['arena_m_by_robots']
    if (isinstance(radio_range, bool) or not isinstance(radio_range, (int, float)) or
            not math.isfinite(radio_range) or radio_range <= 0):
        raise ValueError('radio_range_m phải là số dương hữu hạn')
    if (any(isinstance(v, bool) or not isinstance(v, (int, float)) or
            not math.isfinite(v) for v in (lifetime, deadline)) or
            not 0 < deadline <= lifetime):
        raise ValueError('Cần 0 < delivery_deadline_s <= demand_lifetime_s')
    if (not isinstance(interval, list) or len(interval) != 2 or
            any(isinstance(v, bool) or not isinstance(v, (int, float)) or
                not math.isfinite(v) for v in interval) or
            not lifetime < interval[0] <= interval[1]):
        raise ValueError('demand_interval_s phải là [min, max] với demand_lifetime_s < min <= max')
    if (not isinstance(speed, list) or len(speed) != 2 or
            any(isinstance(v, bool) or not isinstance(v, (int, float)) or
                not math.isfinite(v) for v in speed) or
            not 0 < speed[0] <= speed[1]):
        raise ValueError('mobility_speed_mps phải là [min, max] với 0 < min <= max (m/s)')
    if not isinstance(arenas, dict) or any(str(n) not in arenas for n in sizes):
        raise ValueError('arena_m_by_robots phải có kích thước [rộng, cao] cho từng quy mô robots')
    for n in sizes:
        dimensions = arenas[str(n)]
        if (not isinstance(dimensions, list) or len(dimensions) != 2 or
                any(isinstance(v, bool) or not isinstance(v, (int, float)) or
                    not math.isfinite(v) or v < 4 for v in dimensions) or
                dimensions[0] * dimensions[1] < 2 * n):
            raise ValueError(f'arena_m_by_robots[{n}] cần [rộng, cao] >= 4 m và diện tích >= {2*n} m²')
    config['robots'] = sizes
    config['policies'] = [p for p in POLICIES if p in selected]
    config['output'] = str(Path(config['output']).expanduser().resolve())
    return config


def measure(folder, expected_n, expected_seed, expected_policy,
            demand_lifetime_s=180, delivery_deadline_s=120):
    report = json.loads((folder / 'report.json').read_text())
    if (report['n'], report['seed'], report['policy']) != (
            expected_n, expected_seed, expected_policy):
        raise ValueError(f'Định danh run không khớp thư mục: {folder}')
    jobs = rows(folder / 'run-jobs.csv')
    n = len(jobs)
    if n != report['result']['jobs'] or any(report['result']['gate'].values()) or report['audit']['violation_count']:
        raise ValueError(f'Run thiếu job hoặc không đạt gate: {folder}')
    lifetime_ms = round(demand_lifetime_s * 1000)
    timely_ms = round(delivery_deadline_s * 1000)
    if any(abs(int(j['deadline_ms']) - int(j['release_ms']) - lifetime_ms) > 1
           for j in jobs):
        raise ValueError(f'Thời gian tồn tại của nhu cầu khác cấu hình: {folder}')
    received = [j for j in jobs if int(j['received_at_ms']) >= 0]
    timely = [j for j in received if int(j['received_at_ms']) <=
              int(j['release_ms']) + timely_ms]
    delays = sorted((int(j['received_at_ms']) - int(j['release_ms'])) / 1000 for j in received)
    middle = len(delays) // 2
    median = ((delays[middle] if len(delays) % 2 else (delays[middle - 1] + delays[middle]) / 2)
              if delays else None)
    result = report['result']
    durations = [arg.split('=', 1)[1] for arg in report['command']
                 if arg.startswith('--seconds=')]
    if len(durations) != 1:
        raise ValueError(f'Không xác định được thời gian mô phỏng: {folder}')
    sim_duration_s = float(durations[0])
    if not math.isfinite(sim_duration_s) or sim_duration_s <= 0:
        raise ValueError(f'Thời gian mô phỏng không hợp lệ: {folder}')
    state_path = folder / 'run-state.csv.gz'
    if not state_path.exists():
        raise FileNotFoundError(f'Thiếu trace trạng thái để tính ARDT: {state_path}')
    with gzip.open(state_path, 'rt', newline='') as stream:
        detached_samples = sum(row['role'] == '2' for row in csv.DictReader(stream))
    # Audit() samples every robot once per second. Its partition_ms and
    # unserved_ms count role 3 and out-of-range role 0, respectively. These
    # three states are mutually exclusive, so overlapping robot outages add.
    disconnected_ms = (1000 * detached_samples + result['partition_ms'] +
                       result['unserved_ms'])
    return {
        'jobs': n, 'delivered': len(received),
        'delivered_pct': 100 * len(received) / n if n else None,
        'delivered_by_deadline_pct': 100 * len(timely) / n if n else None,
        'latency_median_s': median,
        'robot_disconnection_mean_s': disconnected_ms / (1000 * expected_n),
        'robot_disconnection_pct': 100 * disconnected_ms /
                                   (1000 * expected_n * sim_duration_s),
        'sim_duration_s': sim_duration_s,
        'verified_moves': result['verified_moves'],
        'radio_range_m': report['flags']['radioRangeM'],
        'demand_interval_s': report.get('demand_interval_s', [190, 250]),
        'demand_lifetime_s': report.get('demand_lifetime_s', 180),
        'mobility_speed_mps': report.get('mobility_speed_mps', [0.15, 0.25]),
        'arena_m': report.get('arena_m', list(default_arena_m(expected_n))),
        'binary_sha256': report['binary_sha256'],
        'input_sha256': report['input_sha256'],
        'omit_source_image_ack': bool(report['flags'].get('omitSourceImageAck', 0)),
    }


def aggregate(values):
    clean = [v for v in values if v is not None and math.isfinite(v)]
    if not clean:
        return {'mean': None, 'min': None, 'max': None, 'n': 0}
    return {'mean': sum(clean) / len(clean), 'min': min(clean),
            'max': max(clean), 'n': len(clean)}


def measure_intergroup(folder, delivery_deadline_s):
    """Classify jobs from each policy's membership at the exact release event."""
    report = json.loads((folder / 'report.json').read_text())
    input_args = [arg[8:] for arg in report['command'] if arg.startswith('--input=')]
    if len(input_args) != 1:
        raise ValueError(f'Không xác định được input của run: {folder}')
    input_dir = Path(input_args[0])
    if not input_dir.is_absolute():
        input_dir = PROJECT / input_dir
    groups_path = input_dir / 'initial_groups.csv'
    if digest(groups_path) != report['input_sha256']['initial_groups.csv']:
        raise ValueError(f'Initial groups không khớp hash run: {folder}')
    state = {int(row['robot_id']): (int(row['role']), int(row['go']))
             for row in rows(groups_path)}
    jobs = rows(folder / 'run-jobs.csv')
    by_id = {int(job['job_id']): job for job in jobs}
    if len(by_id) != len(jobs):
        raise ValueError(f'Job ID trùng lặp: {folder}')
    categories = {}
    detach_events = {'DETACH', 'GO_DETACH', 'PROMOTER_DETACH',
                     'PROMOTER_LEAVE_REQUEST'}
    partition_events = {'LINK_LOSS_DETECTED', 'PROMOTER_LEAVE_FAILED_PARTITIONED',
                        'FORMATION_FAILED_PARTITIONED', 'PARTITIONED',
                        'GO_JOIN_FAILED_PARTITIONED', 'RECOVERY_VERIFY_TIMEOUT',
                        'ROLLBACK_FAILED_PARTITIONED'}
    with gzip.open(folder / 'run-events.csv.gz', 'rt', newline='') as stream:
        for event in csv.DictReader(stream):
            kind = event['event']
            node, peer = int(event['node']), int(event['peer'])
            if kind in detach_events:
                state[node] = (2, -1)
            elif kind in partition_events:
                state[node] = (3, -1)
            elif kind in ('APP_VERIFY', 'ROLLBACK_APP_VERIFIED'):
                state[node] = (0, peer)
            elif kind == 'GROUP_UP':
                state[node] = (1, node)
            elif kind == 'JOB_RELEASE':
                job_id = int(event['detail'].removeprefix('job='))
                job = by_id.get(job_id)
                if (job is None or job_id in categories or
                        int(job['release_ms']) != int(event['time_ms']) or
                        int(job['src']) != node or int(job['dst']) != peer):
                    raise ValueError(f'JOB_RELEASE không khớp jobs.csv: {folder}, {job_id}')
                source_role, source_go = state[node]
                target_role, target_go = state[peer]
                if source_role not in (0, 1) or target_role not in (0, 1):
                    categories[job_id] = 'unassociated'
                elif source_go != target_go:
                    categories[job_id] = 'intergroup'
                else:
                    categories[job_id] = 'intragroup'
    if len(categories) != len(jobs):
        raise ValueError(f'Thiếu sự kiện JOB_RELEASE: {folder}')
    selected = [job for job in jobs
                if categories[int(job['job_id'])] == 'intergroup']
    received = [job for job in selected if int(job['received_at_ms']) >= 0]
    timely = [job for job in received
              if int(job['received_at_ms']) <=
              int(job['release_ms']) + round(delivery_deadline_s * 1000)]
    delays = sorted((int(job['received_at_ms']) - int(job['release_ms'])) / 1000
                    for job in received)
    middle = len(delays) // 2
    median = (delays[middle] if len(delays) % 2 else
              (delays[middle - 1] + delays[middle]) / 2) if delays else None
    return {
        'intergroup_jobs': len(selected),
        'intergroup_delivered': len(received),
        'intergroup_timely': len(timely),
        'intergroup_ddr_pct': 100 * len(received) / len(selected) if selected else None,
        'intergroup_tdr_pct': 100 * len(timely) / len(selected) if selected else None,
        'intergroup_ddr_contribution_pct': 100 * len(received) / len(jobs) if jobs else None,
        'intergroup_tdr_contribution_pct': 100 * len(timely) / len(jobs) if jobs else None,
        'intergroup_mdl_s': median,
        'intragroup_jobs': sum(value == 'intragroup' for value in categories.values()),
        'unassociated_jobs': sum(value == 'unassociated' for value in categories.values()),
    }


def collect_intergroup(config):
    root = Path(config['output'])
    if not root.is_absolute():
        root = PROJECT / root
    records = []
    for n in config['robots']:
        for seed in range(config['seed_start'], config['seed_end'] + 1):
            for policy in config['policies']:
                folder = root / f'n{n}_s{seed}' / policy
                record = {'robots': n, 'seed': seed, 'policy': policy,
                          **measure_intergroup(folder, config['delivery_deadline_s'])}
                records.append(record)
    summary = {str(n): {policy: {
        key: aggregate([row[key] for row in records
                        if row['robots'] == n and row['policy'] == policy])
        for key in ('intergroup_jobs', 'intergroup_delivered', 'intergroup_timely',
                    'intergroup_ddr_pct', 'intergroup_tdr_pct',
                    'intergroup_ddr_contribution_pct',
                    'intergroup_tdr_contribution_pct', 'intergroup_mdl_s',
                    'intragroup_jobs', 'unassociated_jobs')}
        for policy in config['policies']} for n in config['robots']}
    return records, summary


def save_intergroup_summary(config, records, summary):
    root = Path(config['output'])
    if not root.is_absolute():
        root = PROJECT / root
    (root / 'campaign_intergroup_summary.json').write_text(json.dumps({
        'definition': ('Inter-group means source and destination belong to different '
                       'GOs at JOB_RELEASE in each policy. Nodes without an active '
                       'group are counted separately. The inter-group job set and '
                       'denominator can differ by policy. The combined-chart '
                       'DDR/TDR inter-group bars use inter-group jobs as denominator; '
                       'contribution fields use all jobs as denominator but are not '
                       'plotted. Delivery uses received_at_ms at '
                       'destination, not source ACK. MDL uses successful inter-group '
                       'jobs only.'),
        'config': config, 'metrics': summary, 'per_seed': records,
        'note': 'The combined chart uses overall seed min/max error bars on DDR/TDR; no job-count line.'
    }, indent=2, ensure_ascii=False) + '\n')


def collect(config):
    root = Path(config['output'])
    if not root.is_absolute():
        root = PROJECT / root
    selected = config['policies']
    records = []
    for n in config['robots']:
        for seed in range(config['seed_start'], config['seed_end'] + 1):
            batch = []
            for policy in selected:
                folder = root / f"n{n}_s{seed}" / policy
                if not (folder / 'report.json').exists():
                    raise FileNotFoundError(f'Thiếu run {folder}; chạy không có --plot-only trước')
                metric = measure(folder, n, seed, policy,
                                 config['demand_lifetime_s'],
                                 config['delivery_deadline_s'])
                if metric['omit_source_image_ack'] != config['omit_source_image_ack']:
                    raise ValueError(f'Cờ ACK khác cấu hình: {folder}')
                if (metric['radio_range_m'] != config['radio_range_m'] or
                        metric['demand_interval_s'] != config['demand_interval_s'] or
                        metric['demand_lifetime_s'] != config['demand_lifetime_s'] or
                        metric['mobility_speed_mps'] != config['mobility_speed_mps']):
                    raise ValueError(f'Bán kính, chu kỳ, thời gian tồn tại hoặc tốc độ khác cấu hình: {folder}')
                if any(not math.isclose(actual, wanted, rel_tol=0, abs_tol=1e-9)
                       for actual, wanted in zip(metric['arena_m'],
                                                 config['arena_m_by_robots'][str(n)])):
                    raise ValueError(f'Kích thước vùng mô phỏng khác cấu hình: {folder}')
                batch.append(metric)
                records.append({'robots': n, 'seed': seed, 'policy': policy, **metric})
            if len({json.dumps(r['input_sha256'], sort_keys=True) for r in batch}) != 1:
                raise ValueError(f'Đầu vào không giống nhau giữa các policy ở n={n}, seed={seed}')
            if len({r['binary_sha256'] for r in batch}) != 1:
                raise ValueError(f'Binary không giống nhau giữa các policy ở n={n}, seed={seed}')
            if len({r['jobs'] for r in batch}) != 1:
                raise ValueError(f'Số nhu cầu khác nhau giữa các policy ở n={n}, seed={seed}')
    if len({r['binary_sha256'] for r in records}) != 1:
        raise ValueError('Binary thay đổi giữa các seed')
    summary = {str(n): {p: {key: aggregate([r[key] for r in records
                                             if r['robots'] == n and r['policy'] == p])
                             for key in METRICS} for p in selected}
               for n in config['robots']}
    return records, summary


def save(config, records, summary, intergroup_summary, show):
    root = Path(config['output'])
    if not root.is_absolute():
        root = PROJECT / root
    root.mkdir(parents=True, exist_ok=True)
    (root / 'campaign_summary.json').write_text(json.dumps({
        'config': config, 'binary_sha256': records[0]['binary_sha256'],
        'metrics': summary, 'metric_definitions': METRIC_DEFINITIONS, 'per_seed': records,
        'note': ('Bars show seed mean and min/max, not a confidence interval. '
                 'DDR/TDR inter-group rates are conditional on inter-group jobs '
                 'at release, while the dot and whisker show the overall rate. '
                 'The bar reaches the larger of the two rates; hatch position '
                 'shows which rate is lower. Delivery is complete application '
                 'data at destination.')
    }, indent=2, ensure_ascii=False) + '\n')
    with (root / 'campaign_per_seed.csv').open('w', newline='') as stream:
        writer = csv.DictWriter(stream, fieldnames=['robots', 'seed', 'policy', 'jobs', 'delivered', *METRICS])
        writer.writeheader()
        writer.writerows({k: row[k] for k in writer.fieldnames} for row in records)

    import matplotlib
    if not show:
        matplotlib.use('Agg')
    import matplotlib.pyplot as plt
    if show:
        try:
            plt.switch_backend('TkAgg')
        except ImportError as error:
            raise RuntimeError('--show cần desktop và Tkinter') from error
    from matplotlib.patches import Patch

    fig, axes = plt.subplots(2, 3, figsize=(18, 9.5))
    fig.subplots_adjust(left=.065, right=.985, top=.89, bottom=.08,
                        wspace=.29, hspace=.44)
    selected, sizes = config['policies'], config['robots']
    group_width = .82
    bar_width = group_width / len(selected)
    panels = (
        (axes[0, 0], 'delivered_pct', 'DDR', '%',
         'intergroup_ddr_pct'),
        (axes[0, 1], 'delivered_by_deadline_pct', 'TDR', '%',
         'intergroup_tdr_pct'),
        (axes[0, 2], 'latency_median_s', 'MDL', 's', None),
        (axes[1, 0], 'intergroup_mdl_s', 'MDL ngoại cụm', 's', None),
        (axes[1, 1], 'robot_disconnection_pct', 'ARDT', '%', None),
    )
    for ax, key, title, unit, stacked_key in panels:
        for group, n in enumerate(sizes):
            for index, policy in enumerate(selected):
                data = (intergroup_summary if key == 'intergroup_mdl_s' else summary)[str(n)][policy][key]
                mean = data['mean']
                if mean is None:
                    continue
                x = group - group_width / 2 + (index + .5) * bar_width
                color = POLICIES[policy][1]
                width = bar_width * .9
                if stacked_key:
                    intergroup = intergroup_summary[str(n)][policy][stacked_key]['mean']
                    if intergroup is None:
                        raise ValueError(f'Thiếu tỷ lệ ngoại cụm: {n}, {policy}, {key}')
                    if intergroup <= mean:
                        ax.bar(x, intergroup, color=color, edgecolor='#353535',
                               linewidth=.5, width=width)
                        ax.bar(x, mean - intergroup, bottom=intergroup,
                               color='white', edgecolor=color, hatch='///',
                               linewidth=.7, width=width)
                    else:
                        # Here the overall rate is lower; show it with black
                        # hatch on the policy colour, then extend to the
                        # conditional inter-group rate with solid colour.
                        ax.bar(x, mean, color=color, edgecolor='#20242a',
                               hatch='///', linewidth=.7, width=width)
                        ax.bar(x, intergroup - mean, bottom=mean,
                               color=color, edgecolor='#353535',
                               linewidth=.5, width=width)
                    # The dot and min/max whisker refer to the overall rate.
                    ax.errorbar(x, mean,
                                yerr=[[mean - data['min']], [data['max'] - mean]],
                                color='#20242a', capsize=3.5, fmt='o',
                                markersize=3.5, markerfacecolor='#20242a',
                                linewidth=1.1, zorder=5)
                else:
                    ax.bar(x, mean, color=color, edgecolor='#353535',
                           linewidth=.5, width=width)
                    ax.errorbar(x, mean,
                                yerr=[[mean - data['min']], [data['max'] - mean]],
                                color='#30343a', capsize=3.5, fmt='none',
                                linewidth=1, zorder=5)
        subtitle = (METRIC_TITLES[title] if title in METRIC_TITLES
                    else 'Trung vị độ trễ giao dữ liệu ngoại cụm')
        ax.set_title(subtitle, fontsize=10)
        ax.set_ylabel(f'{title} ({unit})')
        ax.set_xlabel('Số robot')
        ax.set_xticks(range(len(sizes)), [str(n) for n in sizes])
        ax.set_xlim(-.65, len(sizes) - .35)
        ax.grid(axis='y', alpha=.32, linestyle='--', linewidth=.7)
        ax.set_axisbelow(True)
        if unit == '%':
            ax.set_ylim(0, 105)

    guide = axes[1, 2]
    guide.axis('off')
    guide.legend(handles=[
        Patch(facecolor=POLICIES[p][1], edgecolor='#353535',
              label=POLICIES[p][0]) for p in selected
    ] + [
        Patch(facecolor='#a9a9a9', edgecolor='#353535',
              label='Màu đặc: riêng ngoại cụm'),
        Patch(facecolor='white', edgecolor='#6b6b6b', hatch='///',
              label='Sọc: tính chung'),
    ], loc='center left', bbox_to_anchor=(.02, .5), frameon=True,
       fontsize=10, handlelength=2.5)

    fig.suptitle('So sánh DPGR: toàn mạng và nhu cầu ngoại cụm',
                 fontsize=15, fontweight='bold', y=.965)
    fig.savefig(root / 'campaign_comparison.png', dpi=180)
    fig.savefig(root / 'campaign_comparison.pdf')
    # The combined figure supersedes the former inter-group-only figure.
    for suffix in ('png', 'pdf'):
        (root / f'campaign_intergroup_comparison.{suffix}').unlink(missing_ok=True)
    print(root / 'campaign_comparison.png')
    print(root / 'campaign_comparison.pdf')
    print(root / 'campaign_summary.json')
    if show:
        fig.canvas.manager.set_window_title('DPGR — so sánh toàn mạng và ngoại cụm')
        plt.show(block=True)
    plt.close(fig)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--config', type=Path,
                        default=PROJECT / 'config/campaign_config.json')
    parser.add_argument('--resume', action='store_true', help='dùng lại run cùng binary/input/flags')
    parser.add_argument('--plot-only', action='store_true', help='chỉ vẽ lại run đã có')
    parser.add_argument('--show', action='store_true', help='mở cửa sổ Matplotlib')
    args = parser.parse_args()
    config = settings(args.config)
    root = Path(config['output'])
    if not root.is_absolute():
        root = PROJECT / root
    if not args.plot_only:
        if not EXE.exists():
            parser.error(f'Chưa build ns-3: {EXE}')
        for n in config['robots']:
            for seed in range(config['seed_start'], config['seed_end'] + 1):
                for policy in config['policies']:
                    run_one(root, n, seed, policy, resume=args.resume,
                            policy_flags=POLICIES[policy][2],
                            demand_interval_s=config['demand_interval_s'],
                            demand_lifetime_s=config['demand_lifetime_s'],
                            mobility_speed_mps=config['mobility_speed_mps'],
                            arena_m=config['arena_m_by_robots'][str(n)],
                            extra={'omitSourceImageAck': int(config['omit_source_image_ack']),
                                   'radioRangeM': config['radio_range_m']})
    records, summary = collect(config)
    intergroup_records, intergroup_summary = collect_intergroup(config)
    save_intergroup_summary(config, intergroup_records, intergroup_summary)
    save(config, records, summary, intergroup_summary, args.show)


if __name__ == '__main__':
    main()
