#!/usr/bin/env python3
"""Export thesis-sized normalized ARDT panels from existing campaign summaries."""
import argparse
import json
from pathlib import Path

import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt

from run_campaign import POLICIES


def draw(summary_path, output_path):
    source = json.loads(summary_path.read_text(encoding='utf-8'))
    config, metrics = source['config'], source['metrics']
    sizes, policies = config['robots'], config['policies']
    bar_width = .82 / len(policies)
    fig, ax = plt.subplots(figsize=(5.18, 3.71), dpi=100)
    maximum = 0.0
    for group, n in enumerate(sizes):
        for index, policy in enumerate(policies):
            data = metrics[str(n)][policy]['robot_disconnection_pct']
            if data['mean'] is None:
                continue
            x = group - .41 + (index + .5) * bar_width
            mean = data['mean']
            maximum = max(maximum, data['max'])
            ax.bar(x, mean, width=bar_width * .9,
                   color=POLICIES[policy][1], edgecolor='#353535', linewidth=.5)
            ax.errorbar(x, mean,
                        yerr=[[mean - data['min']], [data['max'] - mean]],
                        color='#30343a', capsize=3.5, fmt='none', linewidth=1)
    ax.set_title('Tỷ lệ thời gian mất kết nối TB mỗi robot', fontsize=11)
    ax.set_ylabel('ARDT (%)')
    ax.set_xlabel('Số robot')
    ax.set_xticks(range(len(sizes)), [str(n) for n in sizes])
    ax.set_xlim(-.65, len(sizes) - .35)
    ax.set_ylim(0, max(1.0, maximum * 1.10))
    ax.grid(axis='y', alpha=.32, linestyle='--', linewidth=.7)
    ax.set_axisbelow(True)
    fig.tight_layout()
    output_path.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(output_path, dpi=100)
    plt.close(fig)
    print(output_path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--small', type=Path, required=True)
    parser.add_argument('--large', type=Path, required=True)
    parser.add_argument('--output-dir', type=Path, required=True)
    args = parser.parse_args()
    draw(args.small, args.output_dir / 'ARDT1.png')
    draw(args.large, args.output_dir / 'ARDT2.png')


if __name__ == '__main__':
    main()
