#!/usr/bin/env python3
"""Run two real-time loopback trials and draw a standalone SVG from their CSVs."""
import argparse
import csv
import subprocess
from pathlib import Path

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser()
parser.add_argument("--seed", type=int, default=42)
parser.add_argument("--reuse", action="store_true", help="draw existing results in runs/")
parser.add_argument("--baseline", choices=("fixed", "legacy", "no-nack"), default="fixed")
parser.add_argument("--profile", choices=("step", "lossy"), default="step")
args = parser.parse_args()
out = root / "runs"
if (args.profile, args.baseline) != ("step", "fixed"):
    out /= f"{args.profile}-vs-{args.baseline}"
out.mkdir(parents=True, exist_ok=True)


def trial(mode):
    path = out / (mode + ".csv")
    log = path.with_suffix(".log")
    if not args.reuse:
        cmd = [root / "build/weaklink", "--csv", path, "--seed", str(args.seed)]
        cmd.extend(["--profile", args.profile])
        if mode != "adaptive":
            cmd.append("--" + mode)
        print("Running", mode, flush=True)
        with log.open("w") as f:
            subprocess.run(cmd, stdout=f, check=True)
    with path.open() as f:
        rows = [{k: float(v) for k, v in row.items()} for row in csv.DictReader(f)]
    if len(rows) != 30 or any(r["end_ms"] != 500*(i+1) for i, r in enumerate(rows)):
        raise ValueError(f"Expected 30 complete half-second windows in {path}")
    line = log.read_text().splitlines()[-1]
    print(line)
    return rows, dict(p.split("=") for p in line.split())

adaptive, a = trial("adaptive")
baseline, f = trial(args.baseline)
if args.profile == "step" and not min(r["target_kbps"] for r in adaptive[6:18]) < adaptive[-1]["target_kbps"]:
    print("Warning: no recovery observed. Check CPU load and CSV.")
if args.baseline == "fixed" and any(r["target_kbps"] != 1200 for r in baseline):
    raise ValueError("Baseline bitrate changed")

green, orange = "#007467", "#c24b24"
svg = ['<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 960 548" width="960" height="548">',
       '<rect width="960" height="548" fill="#f8fafb"/>',
       '<g font-family="DejaVu Sans, sans-serif" fill="#192e3b">']
def text(x, y, label, size=14, color="#192e3b", weight=400):
    svg.append(f'<text x="{x}" y="{y}" font-size="{size}" fill="{color}" font-weight="{weight}">{label}</text>')
text(32, 42, "WeakLink   /   H.264 over UDP", 24, weight=700)
condition = ("shaded interval: 520 kbps link, 1% random loss" if args.profile == "step"
             else "3000 kbps link, 2% random loss throughout")
text(32, 72, "15 s loopback     •     25 fps     •     " + condition, 15)
title_by_mode = {"fixed": "FIXED", "legacy": "LEGACY", "no-nack": "NACK OFF"}
for x, color, title, stats in [(32, green, "ADAPTIVE", a), (486, orange, title_by_mode[args.baseline], f)]:
    text(x, 113, title, 14, color, 700)
    text(x+124, 113, f'P95  {stats["p95_ms"]} ms    /    Repaired  {stats.get("repaired_frames", "n/a")}', 14)
    text(x, 141, f'{stats["decoded"]} / {stats["sent_frames"]} frames     ·     longest gap {int(stats["longest_gap_ms"])/1000:.2f} s', 17, color, 600)

for y, column, title, maxval in [(200, "target_kbps", "Encoder target  /  kbps", 1200),
                                 (382, "decoded_frames", "Frames decoded per 500 ms", max(15, max(r["decoded_frames"] for r in baseline+adaptive)))]:
    text(32, y-14, title, 15, weight=600)
    if args.profile == "step":
        svg.append(f'<rect x="244" y="{y}" width="336" height="112" fill="#e5ebf1"/>')
    for i in (0, 1, 2):
        h = y+56*i
        svg.append(f'<path d="M76 {h}H916" stroke="#cdd9de"/>')
        text(28, h+5, f"{maxval*(2-i)/2:g}", 13)
    for rows, color in [(baseline, orange), (adaptive, green)]:
        points = []
        for i, row in enumerate(rows):
            h = y+112-112*row[column]/maxval
            points.extend([f"{76+i*28},{h:.1f}", f"{104+i*28},{h:.1f}"])
        dash = ' stroke-dasharray="6 4"' if color == green else ''
        svg.append(f'<polyline points="{" ".join(points)}" fill="none" stroke="{color}" stroke-width="3"{dash}/>')
    for i in range(0, 16, 3):
        text(70+56*i, y+133, f"{i}s", 13)
svg.append("</g></svg>")
chart = out / "comparison.svg"
chart.write_text("\n".join(svg), encoding="utf8")
print(chart)
