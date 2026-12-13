#!/usr/bin/env python3
"""
archflip — Ground-Truth Dump Extractor for samsung-b2q (SM8350)

Unpacks dumps/b2q_dump.tar.gz, decompiles fdt/live.dtb via `dtc`,
and extracts verified hardware evidence (partition sizes, DSI panels,
hall/hinge/lid input & GPIO nodes) into dumps/ground_truth_summary.md
for direct injection into GPT-6.2 Astra [TASK PACKET] prompts.
"""
import argparse
import re
import subprocess
import sys
import tarfile
from pathlib import Path


def run_dtc(dtb_path: Path, dts_path: Path) -> bool:
    if not dtb_path.is_file():
        return False
    res = subprocess.run(
        ["dtc", "-I", "dtb", "-O", "dts", "-o", str(dts_path), str(dtb_path)],
        capture_output=True,
        text=True,
    )
    return res.returncode == 0


def grep_lines(text: str, pattern: str, limit: int = 80) -> list[str]:
    rx = re.compile(pattern, re.IGNORECASE)
    hits = [line for line in text.splitlines() if rx.search(line)]
    return hits[:limit]


def main() -> int:
    ap = argparse.ArgumentParser(description="Parse samsung-b2q device dump into Ground-Truth summary")
    ap.add_argument("archive", nargs="?", default="dumps/b2q_dump.tar.gz", help="Path to b2q_dump.tar.gz")
    ap.add_argument("--out-dir", default="dumps/extracted", help="Directory to extract dump")
    ap.add_argument("--summary", default="dumps/ground_truth_summary.md", help="Output markdown summary")
    args = ap.parse_args()

    archive = Path(args.archive)
    if not archive.is_file():
        print(f"ERROR: Dump archive not found: {archive}", file=sys.stderr)
        print("Run scripts/device/collect_b2q_dump.sh manually on the device first.", file=sys.stderr)
        return 1

    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    with tarfile.open(archive, "r:gz") as tf:
        tf.extractall(out_dir, filter="data")

    dump_root = out_dir / "b2q_dump"
    if not dump_root.is_dir():
        dump_root = out_dir

    dtb = dump_root / "fdt" / "live.dtb"
    dts = dump_root / "fdt" / "live.dts"
    dts_ok = run_dtc(dtb, dts)

    def read_opt(rel: str) -> str:
        p = dump_root / rel
        return p.read_text(errors="replace") if p.is_file() else "<missing>"

    device_info = read_opt("device_info.txt")
    layout = read_opt("partitions/layout.txt")
    display = read_opt("sysfs/display.txt")
    ev_summary = read_opt("input/event_summary.txt")
    sec_sensors = read_opt("sysfs/sec_sensors.txt")
    dmesg_filt = read_opt("logs/dmesg_filtered.txt")

    dts_panel_hits: list[str] = []
    dts_hinge_hits: list[str] = []
    if dts_ok:
        dts_text = dts.read_text(errors="replace")
        dts_panel_hits = grep_lines(dts_text, r"(qcom,mdss-dsi-panel|dsi_.*panel|s6e3|s6e8|panel-name|ub_con)", 80)
        dts_hinge_hits = grep_lines(dts_text, r"(hall|flip|hinge|fold|lid|gpio-keys|gpio_keys)", 80)

    summary_lines = [
        "# samsung-b2q Ground-Truth Summary",
        "",
        f"- Source archive: `{archive}`",
        f"- Decompiled live DTS: `{dts}` ({'OK' if dts_ok else 'MISSING/FAILED'})",
        "",
        "## 1. Device Identity",
        "```text",
        device_info.strip(),
        "```",
        "",
        "## 2. Partition Layout & Verified Sizes (Read-Only)",
        "```text",
        layout.strip(),
        "```",
        "",
        "## 3. Display / Panel Sysfs",
        "```text",
        display.strip(),
        "```",
        "",
        "## 4. Input Devices & Hinge/Hall Candidates",
        "```text",
        ev_summary.strip(),
        "```",
        "",
        "## 5. Samsung Sec Sensor Sysfs",
        "```text",
        sec_sensors.strip(),
        "```",
        "",
        "## 6. Decompiled DTS — Panel Nodes (Preview)",
        "```dts",
        "\n".join(dts_panel_hits) if dts_panel_hits else "<none>",
        "```",
        "",
        "## 7. Decompiled DTS — Hall / Hinge / GPIO-Keys (Preview)",
        "```dts",
        "\n".join(dts_hinge_hits) if dts_hinge_hits else "<none>",
        "```",
        "",
        "## 8. Filtered dmesg (First 120 Lines)",
        "```text",
        "\n".join(dmesg_filt.splitlines()[:120]),
        "```",
        "",
    ]

    summary_path = Path(args.summary)
    summary_path.parent.mkdir(parents=True, exist_ok=True)
    summary_path.write_text("\n".join(summary_lines))
    print(f"Wrote Ground-Truth summary to {summary_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
