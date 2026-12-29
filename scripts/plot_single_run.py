#!/usr/bin/env python3
"""Plot one U9 run or a legacy paired N4 run from saved ns-3 results."""

import argparse
import csv
import gzip
import json
import math
from statistics import median
from collections import Counter, defaultdict
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np


POLICIES = (
    ("dpgr_direct_minimal_idle_role_on", "DPGR đầy đủ", "#247e98"),
    ("dpgr_direct_demand_only", "Chỉ xét nhu cầu", "#d69442"),
    ("fixed_cluster_fixed_role", "Cụm/vai trò cố định", "#82909a"),
)


def read_rows(path):
    path = Path(path)
    if not path.exists():
        path = path.with_name(path.name + ".gz")
    opener = gzip.open if path.suffix == ".gz" else open
    with opener(path, "rt", newline="", encoding="utf-8") as stream:
        return list(csv.DictReader(stream))


def load(case):
    runs = []
    hashes = set()
    inputs = set()
    for directory, name, color in POLICIES:
        folder = case / directory
        report = json.loads((folder / "report.json").read_text())
        jobs = read_rows(folder / "run-jobs.csv")
        result = report["result"]
        if any(result["gate"].values()):
            raise ValueError(f"Cổng an toàn chưa đạt: {folder}: {result['gate']}")
        hashes.add(report["binary_sha256"])
        inputs.add(json.dumps(report["provenance"]["input_sha256"], sort_keys=True))
        runs.append((folder, name, color, result, jobs))
    if len(hashes) != 1 or len(inputs) != 1:
        raise ValueError("Ba cơ chế không dùng cùng binary và đầu vào; không so sánh ghép cặp được")
    return runs


def annotate(ax, bars, fmt):
    for bar in bars:
        ax.annotate(fmt(bar.get_height()),
                    (bar.get_x() + bar.get_width() / 2, bar.get_height()),
                    xytext=(0, 3), textcoords="offset points",
                    ha="center", va="bottom", fontsize=8)


def comparison(case, runs, out):
    names = [row[1] for row in runs]
    colors = [row[2] for row in runs]
    results = [row[3] for row in runs]
    n = int(case.name.split("_")[0][1:])
    horizon_ms = 900_000
    metrics = (
        ("Nhu cầu ACK đúng hạn", [r["timely_ratio"] * 100 for r in results], "%", "%.1f"),
        ("Trễ ACK trung vị khi đúng hạn", [r["ack_delay_median_ms"] / 1000 if r["ack_delay_median_ms"] is not None else 0 for r in results], "giây", "%.1f"),
        ("Xác minh kết nối thành công", [r["verified_moves"] for r in results], "lần", "%.0f"),
        ("Client trong vùng phủ GO", [r["client_in_range_fraction"] * 100 if r["client_in_range_fraction"] is not None else 0 for r in results], "%", "%.1f"),
        ("Thời gian có dịch vụ", [(1 - (r["partition_ms"] + r["unserved_ms"]) / (n * horizon_ms)) * 100 for r in results], "%", "%.1f"),
        ("Lưu lượng điều khiển", [r["control_bytes"] / 1024 for r in results], "KiB", "%.0f"),
    )
    fig, axes = plt.subplots(2, 3, figsize=(16, 9), constrained_layout=True)
    for ax, (title, values, unit, fmt) in zip(axes.flat, metrics):
        bars = ax.bar(range(3), values, color=colors, width=0.62)
        ax.set_title(title, fontsize=11, weight="bold")
        ax.set_xticks(range(3), names, rotation=13, ha="right")
        ax.set_ylabel(unit)
        ax.set_ylim(0, max(values or [0]) * 1.20 + (2 if unit == "%" else 0.5))
        ax.grid(axis="y", alpha=0.2)
        ax.set_axisbelow(True)
        annotate(ax, bars, lambda value: fmt % value)
    fig.suptitle(f"DPGR: {n} robot, 1 seed ghép cặp, 900 giây mô phỏng", fontsize=15, weight="bold")
    fig.savefig(out / "so_sanh_10_robot.png", dpi=170)
    fig.savefig(out / "so_sanh_10_robot.pdf")


def evolution(case, run, out):
    folder, _, _, result, jobs = run
    state = read_rows(folder / "run-state.csv")
    go_counts = Counter()
    for row in state:
        if row["role"] == "1":
            go_counts[int(row["time_ms"])] += 1
    go_times = sorted(go_counts)
    born = sorted(int(j["release_ms"]) for j in jobs)
    timely = sorted(int(j["acked_at_ms"]) for j in jobs
                    if 0 <= int(j["acked_at_ms"]) <= int(j["deadline_ms"]))
    late = sorted(int(j["acked_at_ms"]) for j in jobs
                  if int(j["acked_at_ms"]) > int(j["deadline_ms"]))
    t = np.arange(0, 901)
    fig, axes = plt.subplots(2, 1, figsize=(14, 9), constrained_layout=True)
    ax = axes[0]
    ax.step([v / 1000 for v in go_times], [go_counts[v] for v in go_times],
            where="post", color="#247e98", lw=1.8)
    ax.set(xlim=(0, 900), ylim=(0, max(go_counts.values(), default=0) + 1),
           ylabel="Số GO", title="Vai trò GO thay đổi trong mạng")
    ax.grid(alpha=0.22)
    ax = axes[1]
    ax.step(t, np.searchsorted(born, t * 1000, side="right"), where="post",
            color="#82909a", label="Nhu cầu đã sinh")
    ax.step(t, np.searchsorted(timely, t * 1000, side="right"), where="post",
            color="#23846e", label="ACK đúng hạn")
    if late:
        ax.step(t, np.searchsorted(late, t * 1000, side="right"), where="post",
                color="#ce7b41", label="ACK trễ")
    ax.set(xlim=(0, 900), xlabel="Thời gian mô phỏng (giây)",
           ylabel="Số nhu cầu tích lũy", title="Nhu cầu và ACK blob 50 KiB (proxy ảnh)")
    ax.grid(alpha=0.22)
    ax.legend(frameon=False)
    fig.suptitle(f"DPGR đầy đủ: {case.name} — {result['timely_jobs']}/{result['jobs']} ACK đúng hạn",
                 fontsize=14, weight="bold")
    fig.savefig(out / "dien_bien_mang.png", dpi=170)
    fig.savefig(out / "dien_bien_mang.pdf")


def delivery_metrics(jobs, end_ms):
    """Measure the first complete image at the destination for each demand."""
    received = [job for job in jobs if int(job["received_at_ms"]) >= 0]
    delays = sorted(int(job["received_at_ms"]) - int(job["release_ms"])
                    for job in received)
    if any(delay < 0 for delay in delays):
        raise ValueError("Trace có thời điểm đích nhận đủ dữ liệu trước thời điểm dữ liệu sẵn sàng")
    offered_bytes = sum(int(job["bytes"]) for job in jobs)
    received_bytes = sum(int(job["bytes"]) for job in received)
    expired = sum(int(job["received_at_ms"]) < 0 and int(job["deadline_ms"]) <= end_ms
                  for job in jobs)
    n = len(received)
    return {
        "measurement": "complete_image_at_destination",
        "time_origin": "blob_ready_release_ms",
        "jobs": len(jobs),
        "received_jobs": n,
        "received_job_fraction": n / len(jobs) if jobs else None,
        "expired_unreceived_jobs": expired,
        "open_unreceived_jobs": len(jobs) - n - expired,
        "offered_bytes": offered_bytes,
        "received_bytes": received_bytes,
        "received_byte_fraction": received_bytes / offered_bytes if offered_bytes else None,
        "release_to_complete_ms": {
            "n": n,
            "p50_ms": median(delays) if n else None,
            "p95_ms": delays[math.ceil(0.95 * n) - 1] if n else None,
        },
    }


def plot_u9(folder, output):
    report = json.loads((folder / "report.json").read_text())
    metrics = json.loads((folder / "run-u7-metrics.json").read_text())
    if (report["audit"]["violation_count"] or any(report["result"]["gate"].values())
            or metrics != report["u7_metrics"]):
        raise ValueError(f"Audit hoặc số liệu không khớp báo cáo lượt chạy: {folder}")
    jobs = read_rows(folder / "run-jobs.csv")
    series = read_rows(folder / "run-series.csv")
    summary = read_rows(folder / "run-summary.csv")[0]
    horizon = float(summary["seconds"])
    delivery = delivery_metrics(jobs, round(horizon * 1000))
    title = f"DPGR U9 · {report['n']} robot · seed {report['seed']} · {report['policy']}"
    output.mkdir(parents=True, exist_ok=True)
    (output / "delivery_u9.json").write_text(json.dumps(delivery, indent=2) + "\n")

    def save(fig, stem):
        fig.suptitle(title, fontsize=15, weight="bold")
        for extension in ("png", "pdf"):
            fig.savefig(output / f"{stem}.{extension}", dpi=170)

    def bars(ax, labels, values, heading, unit):
        positions = range(len(labels))
        ax.barh(positions, values, color="#00D800")
        ax.set_yticks(positions, labels)
        ax.invert_yaxis()
        ax.set(title=heading, xlabel=unit, xlim=(0, max(values + [1]) * 1.23))
        for index, value in enumerate(values):
            ax.annotate(f"{value:.3g}", (value, index), xytext=(4, 0),
                        textcoords="offset points", va="center")
        ax.grid(axis="x", alpha=0.2)
        ax.set_axisbelow(True)

    fig, axes = plt.subplots(3, 2, figsize=(13, 10), constrained_layout=True)
    total = delivery["jobs"]
    received = delivery["received_jobs"]
    rate = f"{received}/{total}, {received / total:.1%}" if total else "0 nhu cầu"
    bars(axes[0, 0], ["Đích nhận đủ", "Hết hạn, chưa đủ", "Chưa hết hạn, chưa đủ"],
         [delivery[key] for key in ("received_jobs", "expired_unreceived_jobs",
                                    "open_unreceived_jobs")],
         f"DDR — kết quả nhu cầu ({rate})", "Số nhu cầu")
    bars(axes[0, 1], ["Phát sinh", "Đích nhận đủ"],
         [delivery[key] / 1024 for key in ("offered_bytes", "received_bytes")],
         "Dung lượng dữ liệu ứng dụng", "KiB")
    latency = delivery["release_to_complete_ms"]
    if latency["n"]:
        bars(axes[1, 0], ["p50", "p95"],
             [latency[key] / 1000 for key in ("p50_ms", "p95_ms")],
             f"Độ trễ giao dữ liệu (MDL=p50; n={latency['n']})", "Giây")
    else:
        axes[1, 0].set_title("Độ trễ giao dữ liệu (MDL=p50)")
        axes[1, 0].text(0.5, 0.5, "Không có lượt nhận đủ dữ liệu", ha="center",
                        transform=axes[1, 0].transAxes)
        axes[1, 0].set_axis_off()
    sd = metrics["sd"]
    bars(axes[1, 1], ["Snapshot GO", "Yêu cầu", "Phản hồi"],
         [sd.get(f"{key}_bytes", 0) / 1024 for key in
         ("GS", "TRANSFER_REQUEST", "TRANSFER_RESPONSE")], "Thành phần SD của CTL", "KiB")
    cases = metrics["case"]
    bars(axes[2, 0], ["Không gắn giao dịch", "Nguồn chuyển", "Đích chuyển", "Relay chuyển"],
         [cases.get(key, {}).get("jobs", 0) for key in ("0", "2", "3", "4")],
         "Nhu cầu theo case ghi nhận", "Số nhu cầu")
    bars(axes[2, 1], ["Giao dữ liệu cho relay", "Relay giao tới đích"],
         [metrics["image"][key] / 1024 for key in
          ("custody_wire_tx_bytes", "delivery_wire_tx_bytes")],
         "Dữ liệu phát ở hai chặng relay", "KiB")
    save(fig, "tong_quan_u9")

    fig, (topology, demand) = plt.subplots(2, 1, figsize=(11, 7), sharex=True,
                                            constrained_layout=True)
    times = [int(row["time_ms"]) / 1000 for row in series]
    for key, label in (("active_go", "GO"), ("partitioned", "Robot mất cụm")):
        topology.step(times, [int(row[key]) for row in series], where="post", label=label)
    topology.set(title="Trạng thái mạng", ylabel="Số robot")
    series_by_outcome = (
        ("Nhu cầu đã phát sinh", [int(row["release_ms"]) for row in jobs]),
        ("Đích đã nhận đủ dữ liệu", [int(row["received_at_ms"]) for row in jobs
                                 if int(row["received_at_ms"]) >= 0]),
    )
    for label, timestamps in series_by_outcome:
        seconds = sorted(t / 1000 for t in timestamps)
        demand.step([0, *seconds, horizon], [0, *range(1, len(seconds) + 1), len(seconds)],
                    where="post", label=label)
    demand.set(title="Nhu cầu và dữ liệu nhận hoàn chỉnh tại đích", ylabel="Số nhu cầu tích lũy",
               xlabel="Thời gian mô phỏng (giây)", xlim=(0, horizon))
    for ax in (topology, demand):
        ax.grid(alpha=0.2)
        ax.legend(frameon=False)
    save(fig, "dien_bien_u9")
    return ("tong_quan_u9.png", "dien_bien_u9.png")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("case", type=Path, help="thư mục policy U9 hoặc thư mục seed N4/U9")
    parser.add_argument("--out", type=Path, help="mặc định: thư mục lượt chạy/figures")
    parser.add_argument("--show", action="store_true",
                        help="mở hai cửa sổ Matplotlib sau khi lưu hình")
    args = parser.parse_args()
    if args.show:
        try:
            plt.switch_backend("TkAgg")
        except ImportError:
            parser.error("--show cần màn hình đồ họa và Tkinter. Bỏ --show để chỉ xuất PNG/PDF.")
    case = args.case.resolve()
    folder = case if (case / "run-u7-metrics.json").is_file() else case / "new_full"
    if (folder / "run-u7-metrics.json").is_file():
        output = (args.out or folder / "figures").resolve()
        names = plot_u9(folder, output)
    else:
        runs = load(case)
        output = (args.out or case / "figures").resolve()
        output.mkdir(parents=True, exist_ok=True)
        comparison(case, runs, output)
        evolution(case, runs[0], output)
        names = ("so_sanh_10_robot.png", "dien_bien_mang.png")
    for name in names:
        print(output / name)
    if args.show:
        for number, name in zip(plt.get_fignums(), names):
            plt.figure(number).canvas.manager.set_window_title(Path(name).stem)
        plt.show(block=True)
    plt.close("all")


if __name__ == "__main__":
    main()
