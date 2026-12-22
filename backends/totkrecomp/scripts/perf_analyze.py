#!/usr/bin/env python3
"""Parse TOTK OHOS perf-suite logs and screenshots into summary.csv + report.md.

Input layout (created by run_perf_suite.ps1):
  <suite-dir>/cases.json                 list of {id, group, desc, scene_lines, out_lines, ini, env, seconds}
  <suite-dir>/logs/<id>.startup.log      hilog lines captured after entering game / warmup (before sample)
  <suite-dir>/logs/<id>.sample.log       hilog lines captured after clearing log + sampling for <seconds>
  <suite-dir>/shots/<id>_start.jpeg      screenshot before sample
  <suite-dir>/shots/<id>_end.jpeg        screenshot after sample

Usage: python perf_analyze.py <suite-dir>
"""
from __future__ import annotations

import csv
import json
import math
import re
import statistics
import sys
from pathlib import Path

try:
    from PIL import Image
except Exception:  # pragma: no cover - Pillow is optional
    Image = None

PERF_RE = re.compile(
    r"\[ohos-perf\]\s+([\d.]+)\s+fps\s+\|\s+cpu\s+([\d.]+)\s+ms\s+\|\s+gpu\s+([\d.]+)\s+ms\s+\|\s+"
    r"game\s+([\d.]+)\s+ms\s+\|\s+target\s+([\d.]+)\s+ms\s+\|\s+res\s+x([\d.]+)\s+\|\s+(\w+)\s+\|\s+(\w+)\s+\|\s+frames\s+(\d+)"
)
PACE_RE = re.compile(
    r"\[pace\]\s+period\s+([\d.]+)\s+blocked\s+([\d.]+)\s+busy\s+([\d.]+)\s+ms\s+exec\s+([\d.]+)\s+tex\s+([\d.]+)\s+"
    r"interval\s+(\d+)\s+slow\s+(\d+)\s+game\s+([\d.]+)\s+render\s+([\d.]+)\s+gpu\s+([\d.]+)"
)
GPU_ROW_RE = re.compile(r"\[gpuprof\]\s+([\d.]+)\s+ms\s+([\d.]+)%\s+(.*)$")
GPU_HEAD_RE = re.compile(r"\[gpuprof\]\s+(\d+)\s+marks,\s+([\d.]+)\s+ms\s+first to last")


def pct(values: list[float], p: float) -> float:
    if not values:
        return float("nan")
    s = sorted(values)
    if len(s) == 1:
        return s[0]
    k = (len(s) - 1) * p
    lo = int(math.floor(k))
    hi = int(math.ceil(k))
    if lo == hi:
        return s[lo]
    return s[lo] + (s[hi] - s[lo]) * (k - lo)


def mean(values: list[float]) -> float:
    return statistics.fmean(values) if values else float("nan")


def low1_fps(periods: list[float]) -> float:
    """Approximate 1% low FPS = 1000 / mean of the slowest 1% frame periods (at least one frame)."""
    if not periods:
        return float("nan")
    s = sorted(periods)
    n = max(1, len(s) // 100)
    return 1000.0 / mean(s[-n:])


def parse_log(text: str) -> dict:
    perf = []
    pace = []
    gpu_headers = []
    gpu_rows = []
    for line in text.splitlines():
        m = PERF_RE.search(line)
        if m:
            perf.append({
                "fps": float(m.group(1)),
                "cpu": float(m.group(2)),
                "gpu": float(m.group(3)),
                "game": float(m.group(4)),
                "target": float(m.group(5)),
                "res": float(m.group(6)),
                "mode": m.group(7),
                "native": m.group(8),
                "frames": int(m.group(9)),
            })
            continue
        m = PACE_RE.search(line)
        if m:
            pace.append({
                "period": float(m.group(1)),
                "blocked": float(m.group(2)),
                "busy": float(m.group(3)),
                "exec": float(m.group(4)),
                "tex": float(m.group(5)),
                "interval": int(m.group(6)),
                "slow": int(m.group(7)),
                "game": float(m.group(8)),
                "render": float(m.group(9)),
                "gpu": float(m.group(10)),
            })
            continue
        m = GPU_HEAD_RE.search(line)
        if m:
            gpu_headers.append({"marks": int(m.group(1)), "total_ms": float(m.group(2))})
            continue
        m = GPU_ROW_RE.search(line)
        if m:
            label = m.group(3).strip()
            if ", " in label and label.endswith("draws"):
                label = label.rsplit(", ", 1)[0]
            gpu_rows.append({"ms": float(m.group(1)), "pct": float(m.group(2)), "label": label})
    return {"perf": perf, "pace": pace, "gpu_headers": gpu_headers, "gpu_rows": gpu_rows}


def gpu_category(label: str) -> str:
    s = label.lower()
    if s.startswith("present: upscale"):
        return "present_upscale"
    if s.startswith("present:") or s.startswith("present "):
        return "present_other"
    if s.startswith("dispatch"):
        return "dispatch"
    if s.startswith("copy") or "copy" in s or "feedback" in s:
        return "copy_feedback"
    m = re.search(r"(\d+)x(\d+)", s)
    mp = (int(m.group(1)) * int(m.group(2)) / 1_000_000.0) if m else 0.0
    if s.startswith("pass: 0 color") or (s.startswith("pass:") and "color 0" in s):
        return "depth_shadow_pass"
    if mp >= 1.5:
        return "pass_large_ge_1.5MP"
    if mp >= 0.7:
        return "pass_mid_0.7_1.5MP"
    if mp > 0:
        return "pass_small_lt_0.7MP"
    return "pass_other"


def analyze_gpuprof(rows: list[dict], headers: list[dict]) -> tuple[dict, list[dict]]:
    cats: dict[str, dict] = {}
    for r in rows:
        c = gpu_category(r["label"])
        d = cats.setdefault(c, {"category": c, "ms": 0.0, "pct": 0.0, "rows": 0})
        d["ms"] += r["ms"]
        d["pct"] += r["pct"]
        d["rows"] += 1
    cat_rows = sorted(cats.values(), key=lambda x: -x["ms"])
    top_rows = sorted(rows, key=lambda x: -x["ms"])[:20]
    summary = {
        "profiles": len(headers),
        "total_ms": mean([h["total_ms"] for h in headers]) if headers else float("nan"),
        "marks": int(mean([h["marks"] for h in headers])) if headers else 0,
        "rows": len(rows),
    }
    return (summary, cat_rows + [{"top": x} for x in top_rows])


def shot_bbox(path: Path) -> dict:
    out = {"exists": path.exists(), "bbox": "", "w": "", "h": "", "x0": "", "y0": "", "note": ""}
    if not path.exists():
        return out
    if Image is None:
        out["note"] = "Pillow missing"
        return out
    try:
        im = Image.open(path).convert("RGB")
        ow, oh = im.size
        # Downsample for speed; threshold dark bars (luma > 18 counts as picture content).
        sw = 800
        sh = max(1, int(oh * sw / ow))
        small = im.resize((sw, sh))
        px = small.load()
        x0, y0, x1, y1 = sw, sh, -1, -1
        for y in range(sh):
            for x in range(sw):
                r, g, b = px[x, y]
                if (r * 299 + g * 587 + b * 114) // 1000 > 18:
                    if x < x0: x0 = x
                    if x > x1: x1 = x
                    if y < y0: y0 = y
                    if y > y1: y1 = y
        if x1 < 0:
            out.update(bbox="black", w=0.0, h=0.0, x0=0.0, y0=0.0, note="all dark")
        else:
            out.update(
                bbox=f"{x0},{y0},{x1 + 1},{y1 + 1}",
                w=round((x1 - x0 + 1) / sw, 3),
                h=round((y1 - y0 + 1) / sh, 3),
                x0=round(x0 / sw, 3),
                y0=round(y0 / sh, 3),
                note=f"orig {ow}x{oh}",
            )
    except Exception as e:  # pragma: no cover
        out["note"] = f"error: {e}"
    return out


def pick_startup_evidence(text: str) -> str:
    keys = [
        "[vk] display scaling",
        "[post]",
        "[hdr] active",
        "compose pass enabled",
        "[ohos-gpu]",
        "[ohos-pin]",
        "[totk-ohos] env: loaded",
        "guest heap",
        "heap placement failed",
        "[opengtx]",
        "[vk] async",
    ]
    found = []
    for line in text.splitlines():
        s = line.strip()
        for k in keys:
            if k in s:
                if "env: loaded" in s and "env-dev-perf" not in s and "env-dev" not in s:
                    continue
                found.append(s)
                break
        if len(found) >= 14:
            break
    # Compact the hilog prefix.
    out = []
    for f in found:
        if "TOTKRecomp" in f:
            f = f.split("TOTKRecomp", 1)[1].lstrip(": ").strip()
        out.append(f)
    return " ; ".join(out)


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: perf_analyze.py <suite-dir>")
        return 2
    d = Path(sys.argv[1])
    cases = json.loads((d / "cases.json").read_text(encoding="utf-8"))
    rows = []
    details = []
    for c in cases:
        cid = c["id"]
        startup_p = d / "logs" / f"{cid}.startup.log"
        sample_p = d / "logs" / f"{cid}.sample.log"
        startup = startup_p.read_text(encoding="utf-8", errors="ignore") if startup_p.exists() else ""
        sample = sample_p.read_text(encoding="utf-8", errors="ignore") if sample_p.exists() else ""
        parsed = parse_log(sample)
        perf, pace = parsed["perf"], parsed["pace"]
        fps = [x["fps"] for x in perf]
        gpu = [x["gpu"] for x in perf]
        cpu = [x["cpu"] for x in perf]
        game = [x["game"] for x in perf]
        periods = [x["period"] for x in pace]
        res = [x["res"] for x in perf]
        row = {
            "case": cid,
            "group": c.get("group", ""),
            "desc": c.get("desc", ""),
            "scene": c.get("scene_lines", ""),
            "out": c.get("out_lines", ""),
            "display_scaling": c.get("display_scaling") or c.get("ini", {}).get("output_scaling", "display"),
            "samples": len(perf),
            "fps_mean": round(mean(fps), 2) if fps else "",
            "fps_min": round(min(fps), 2) if fps else "",
            "fps_max": round(max(fps), 2) if fps else "",
            "gpu_ms_mean": round(mean(gpu), 2) if gpu else "",
            "gpu_ms_min": round(min(gpu), 2) if gpu else "",
            "gpu_ms_max": round(max(gpu), 2) if gpu else "",
            "cpu_ms_mean": round(mean(cpu), 2) if cpu else "",
            "game_ms_mean": round(mean(game), 2) if game else "",
            "frame_p50_ms": round(pct(periods, 0.50), 2) if periods else "",
            "frame_p95_ms": round(pct(periods, 0.95), 2) if periods else "",
            "frame_p99_ms": round(pct(periods, 0.99), 2) if periods else "",
            "low1_fps": round(low1_fps(periods), 2) if periods else "",
            "pace_frames": len(periods),
            "slow_frames": sum(1 for x in pace if x["slow"]),
            "dynres_changes": sample.count("[dynres]"),
            "status": "OK" if len(perf) >= 2 else "NO_DATA",
        }
        end_bb = shot_bbox(d / "shots" / f"{cid}_end.jpeg")
        start_bb = shot_bbox(d / "shots" / f"{cid}_start.jpeg")
        row["shot_w"] = end_bb.get("w", "")
        row["shot_h"] = end_bb.get("h", "")
        row["shot_x0"] = end_bb.get("x0", "")
        row["shot_y0"] = end_bb.get("y0", "")
        row["config"] = json.dumps({"ini": c.get("ini_overrides", c.get("ini", {})), "env": c.get("env", {})}, ensure_ascii=False)
        evidence = pick_startup_evidence(startup)
        row["evidence"] = evidence
        rows.append(row)

        gp_summary, gp_rows = analyze_gpuprof(parsed["gpu_rows"], parsed["gpu_headers"])
        details.append({
            "case": cid,
            "desc": c.get("desc", ""),
            "row": row,
            "gpuprof": gp_summary,
            "gpuprof_cats": [x for x in gp_rows if "category" in x],
            "gpuprof_top": [x["top"] for x in gp_rows if "top" in x],
            "shot_start": start_bb,
            "shot_end": end_bb,
            "startup_lines": [l for l in startup.splitlines() if "TOTKRecomp" in l][-25:],
        })
        # Save raw GPU profile lines for inspection.
        gpu_raw = [l for l in sample.splitlines() if "[gpuprof]" in l]
        if gpu_raw:
            (d / "logs" / f"{cid}.gpuprof.log").write_text("\n".join(gpu_raw) + "\n", encoding="utf-8")

    # summary.csv
    fields = [
        "case", "group", "desc", "scene", "out", "display_scaling", "samples",
        "fps_mean", "fps_min", "fps_max", "gpu_ms_mean", "gpu_ms_min", "gpu_ms_max",
        "cpu_ms_mean", "game_ms_mean", "frame_p50_ms", "frame_p95_ms", "frame_p99_ms", "low1_fps",
        "pace_frames", "slow_frames", "dynres_changes", "shot_w", "shot_h", "shot_x0", "shot_y0",
        "status", "evidence", "config",
    ]
    with (d / "summary.csv").open("w", newline="", encoding="utf-8-sig") as f:
        w = csv.DictWriter(f, fieldnames=fields)
        w.writeheader()
        for r in rows:
            w.writerow(r)

    # report.md
    base = next((r for r in rows if r["case"].startswith("base_")), None)
    def delta(r, field, inv=False):
        try:
            if not base or r.get(field) == "" or base.get(field) == "":
                return ""
            if r["case"] == base["case"]:
                return "baseline"
            b = float(base[field]); v = float(r[field])
            if b == 0:
                return ""
            d = (v - b) / b * 100.0
            if inv:
                d = -d
            return f"{d:+.1f}%"
        except Exception:
            return ""

    lines = []
    lines.append("# TOTK 性能批量测试报告（自动生成）\n")
    lines.append(f"目录：`{d}` · 用例数：{len(rows)} · 有效：{sum(1 for r in rows if r['status']=='OK')}\n")
    lines.append("## 1. 汇总表\n")
    lines.append("| 用例 | 场景→输出 | 缩放 | FPS 均值 (min–max) | GPU ms | CPU ms | 帧时 p50/p95/p99 | 1% low FPS | 相对基线 FPS | 截图内容宽×高 | 状态 |")
    lines.append("|---|---|---|---|---|---|---|---|---|---|---|")
    for r in rows:
        sc = f"{r['scene']}→{r['out']}"
        fps_s = f"{r['fps_mean']} ({r['fps_min']}–{r['fps_max']})" if r["fps_mean"] != "" else "—"
        gpu_s = f"{r['gpu_ms_mean']}" if r["gpu_ms_mean"] != "" else "—"
        cpu_s = f"{r['cpu_ms_mean']}" if r["cpu_ms_mean"] != "" else "—"
        ft_s = f"{r['frame_p50_ms']}/{r['frame_p95_ms']}/{r['frame_p99_ms']}" if r["frame_p50_ms"] != "" else "—"
        l1_s = f"{r['low1_fps']}" if r["low1_fps"] != "" else "—"
        bb_s = f"{r['shot_w']}×{r['shot_h']} @({r['shot_x0']},{r['shot_y0']})" if r["shot_w"] != "" else "—"
        lines.append(f"| {r['case']} | {sc} | {r['display_scaling']} | {fps_s} | {gpu_s} | {cpu_s} | {ft_s} | {l1_s} | {delta(r,'fps_mean')} | {bb_s} | {r['status']} |")

    lines.append("\n## 2. 诊断摘要\n")
    for det in details:
        r = det["row"]
        lines.append(f"### {r['case']} — {r['desc']}\n")
        lines.append(f"- 状态：**{r['status']}**；样本 {r['samples']} 段；dynres 变化 {r['dynres_changes']} 次；截图内容占比（宽×高，左上起点）：{r['shot_w']}×{r['shot_h']} @({r['shot_x0']},{r['shot_y0']})")
        if r["evidence"]:
            lines.append(f"- 启动日志证据：`{r['evidence']}`")
        if det["gpuprof"]["profiles"]:
            gp = det["gpuprof"]
            lines.append(f"- GPU 单帧归因：抓取 {gp['profiles']} 帧，平均总时长 **{gp['total_ms']:.2f} ms**（平均 {gp['marks']} 段/帧）")
            for c in det["gpuprof_cats"]:
                lines.append(f"  - {c['category']}: {c['ms']:.2f} ms ({c['pct']:.1f}%) / {c['rows']} 段")
            if det["gpuprof_top"]:
                lines.append("  - 最大单段 Top 5：")
                for t in det["gpuprof_top"][:5]:
                    lines.append(f"    - {t['ms']:.2f} ms: `{t['label'][:150]}`")
        lines.append("")

    lines.append("## 3. 如何读这份报告\n")
    lines.append("- `fps_mean` / `gpu_ms_mean` 来自 `[ohos-perf]` 每约 5 秒的汇总；`frame_p50/p95/p99` 与 `1% low` 来自 `[pace]` 逐帧日志（`perf_pace=1`）。")
    lines.append("- 场景分辨率由 `LARECOMP_SCALE=<scene_lines>/900` 强制，输出分辨率由 ini `output` 控制，动态分辨率未启用；`dynres_changes` 应为 0。")
    lines.append("- 截图 `shot_w/shot_h` 是阈值亮度 >18 的非黑内容包围盒占全屏比例；`display` 上屏缩放若能全屏，应接近 `1.0×1.0 @(0,0)`，若仍是左上约 2/3 小区域，则宽高约 0.66 且明显偏移。")
    lines.append("- `NO_DATA` 通常表示自动点击未进入游戏/采样期间无 `[ohos-perf]`；请查看 `shots/<id>_end.jpeg` 与 `logs/<id>.sample.log`，必要时用 `-ManualConfirm` 重跑。\n")
    (d / "report.md").write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"wrote {d / 'summary.csv'} and {d / 'report.md'}")
    ok = sum(1 for r in rows if r["status"] == "OK")
    print(f"cases: {len(rows)}, OK: {ok}, NO_DATA: {len(rows) - ok}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())