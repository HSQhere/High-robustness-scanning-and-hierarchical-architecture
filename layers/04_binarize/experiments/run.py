"""Reproduce the current QR experiment without legacy paper sweeps."""
import argparse
import csv
import hashlib
import json
import platform
import sys
import time
import zlib
from collections import defaultdict
from pathlib import Path

import cv2
import numpy as np

from qr_pipeline import DEFAULT_EQUALIZE, decode_with_fallback, equalize, \
    make_wechat, paper2_backup

HERE = Path(__file__).resolve().parent
DATA = HERE / "data"
ARMS = ["original", "equalize_default", "equalize_opt", "paper2_2size",
        "optimized_then_paper2"]
TYPES = ["glare_code", "glare_finder", "mixed", "weak_global",
         "strong_global", "gradient"]
SEVERITIES = ["mild", "medium", "severe"]


def make_canvas(gray, border=100, background=230):
    h, w = gray.shape
    out = np.full((h + 2 * border, w + 2 * border), background, np.uint8)
    out[border:border + h, border:border + w] = gray
    return out


def illumination_field(h, w, kind, severity):
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    nx, ny = xx / w, yy / h
    sigma = 0.10 + 0.04 * severity

    def gauss(cx, cy, size=sigma):
        return np.exp(-((nx - cx) ** 2 + (ny - cy) ** 2) / (2 * size ** 2))

    if kind == "glare_code":
        return np.clip(1 + [1.2, 2.0, 3.0][severity] * gauss(.65, .55), .05, 4)
    if kind == "glare_finder":
        return np.clip(1 + [1.2, 2.0, 3.0][severity] * gauss(.15, .15), .05, 4)
    if kind == "mixed":
        peak, depth = [1.0, 1.8, 2.8][severity], [.4, .6, .8][severity]
        return np.clip(1 + peak * gauss(.78, .22) - depth * gauss(.22, .78), .05, 4)
    if kind == "gradient":
        amp = [.6, 1.0, 1.4][severity]
        return np.clip(1 + amp * (nx - .5) + .5 * amp * (ny - .5), .05, 4)
    if kind == "weak_global":
        return np.full((h, w), [.50, .35, .22][severity], np.float32)
    if kind == "strong_global":
        return np.full((h, w), [1.5, 2.2, 3.0][severity], np.float32)
    raise ValueError(kind)


def apply_illumination(canvas, kind, severity, seed=1234):
    h, w = canvas.shape
    field = illumination_field(h, w, kind, severity)
    rng = np.random.default_rng(seed + 17 * severity)
    noise = rng.normal(0, [2, 4, 6][severity], (h, w))
    return np.clip(canvas.astype(np.float32) * field + noise, 0, 255).astype(np.uint8)


def scope_for(dataset, base, tuning_sources):
    if dataset == "paper1":
        return "reference"
    if dataset == "real":
        return "tune_source" if base in tuning_sources else "heldout"
    return "tune" if base in tuning_sources else "heldout"


def build_items(max_bases=0, tune_bases=4):
    manifest = DATA / "szentandrasi_light" / "manifest.csv"
    with open(manifest, encoding="utf-8") as f:
        real_rows = [r for r in csv.DictReader(f) if r["roi_ok"] == "1"]
    if max_bases:
        real_rows = real_rows[:max_bases]
    tuning_sources = {r["file"] for r in real_rows[:tune_bases]}
    items = []

    for row in real_rows:
        path = DATA / "szentandrasi_light" / "roi600" / row["roi"]
        gray = cv2.imread(str(path), cv2.IMREAD_GRAYSCALE)
        if gray is None:
            raise RuntimeError(f"cannot read ROI {path}")
        items.append(dict(dataset="real", base=row["file"], condition="real",
                          severity="real", gray=gray, expected=row["expected_text"],
                          scope=scope_for("real", row["file"], tuning_sources)))

    paper_dir = DATA / "paper1_figures"
    with open(paper_dir / "manifest.csv", encoding="utf-8") as f:
        for row in csv.DictReader(f):
            path = paper_dir / row["file"]
            gray = cv2.imread(str(path), cv2.IMREAD_GRAYSCALE)
            if gray is None:
                raise RuntimeError(f"cannot read Paper 1 input {path}")
            gray = cv2.resize(gray, (600, 600), interpolation=cv2.INTER_CUBIC)
            items.append(dict(dataset="paper1", base=row["file"], condition=row["label"],
                              severity="paper", gray=gray,
                              expected=row["expected_text"],
                              scope=scope_for("paper1", row["file"], tuning_sources)))

    for row in real_rows:
        base = cv2.imread(str(DATA / "szentandrasi_light" / "roi600" / row["roi"]),
                          cv2.IMREAD_GRAYSCALE)
        canvas = make_canvas(base)
        seed = zlib.crc32(row["file"].encode()) & 0xFFFF
        for kind in TYPES:
            for severity_index, severity in enumerate(SEVERITIES):
                gray = apply_illumination(canvas, kind, severity_index, seed)
                items.append(dict(dataset="synthetic", base=row["file"],
                                  condition=kind, severity=severity, gray=gray,
                                  expected=row["expected_text"],
                                  scope=scope_for("synthetic", row["file"],
                                                  tuning_sources)))
    expected = {"real": max_bases or 22, "paper1": 5,
                "synthetic": (max_bases or 22) * 18}
    actual = defaultdict(int)
    for item in items:
        actual[item["dataset"]] += 1
    if dict(actual) != expected:
        raise RuntimeError(f"data count mismatch: expected {expected}, got {dict(actual)}")
    return items


def _decode_one(wx, image, expected):
    expected = (expected or "").strip()
    for inverted in (False, True):
        candidate = 255 - image if inverted else image
        try:
            texts, _ = wx.detectAndDecode(candidate)
            text = texts[0].strip() if texts else ""
        except Exception:
            text = ""
        if expected and text == expected:
            return 1, int(inverted), text
    return 0, 0, ""


def _timed(fn):
    start = time.perf_counter()
    result = fn()
    return result, (time.perf_counter() - start) * 1000.0


def evaluate_item(item, wx):
    gray, expected = item["gray"], item["expected"]
    rows = []
    arms = {
        "original": lambda: gray,
        "equalize_default": lambda: equalize(gray, 1.0, 3.0, 200.0),
        "equalize_opt": lambda: equalize(gray, **DEFAULT_EQUALIZE),
        "paper2_2size": lambda: paper2_backup(gray)[0],
    }
    images = {}
    for arm, fn in arms.items():
        image, pre_ms = _timed(fn)
        images[arm] = image
        (ok, inverted, text), decode_ms = _timed(
            lambda: _decode_one(wx, image, expected))
        rows.append(dict(arm=arm, ok=ok, inverted=inverted, text=text,
                         preprocess_ms=pre_ms, decode_ms=decode_ms,
                         total_ms=pre_ms + decode_ms))
    route, total_ms = _timed(lambda: decode_with_fallback(
        gray, expected, wx, lambda g: equalize(g, **DEFAULT_EQUALIZE)))
    rows.append(dict(arm="optimized_then_paper2", ok=route["ok"],
                     inverted=0, text=route["text"],
                     preprocess_ms=total_ms, decode_ms=0.0, total_ms=total_ms,
                     used_backup=route["used_backup"]))
    return rows


def aggregate(rows):
    out = {}
    for ds in sorted({r["dataset"] for r in rows}):
        for arm in ARMS:
            sub = [r for r in rows if r["dataset"] == ds and r["arm"] == arm]
            if not sub:
                continue
            total = [r["total_ms"] for r in sub]
            out[f"{ds}/{arm}"] = {
                "n": len(sub), "ok": sum(r["ok"] for r in sub),
                "rate": sum(r["ok"] for r in sub) / len(sub),
                "total_ms_p50": float(np.median(total)),
                "total_ms_p95": float(np.percentile(total, 95)),
            }
    return out


def by_condition(rows):
    keys = sorted({(r["condition"], r["severity"]) for r in rows
                   if r["dataset"] == "synthetic"})
    out = []
    for condition, severity in keys:
        row = {"condition": condition, "severity": severity}
        for arm in ARMS:
            sub = [r for r in rows if r["dataset"] == "synthetic"
                   and r["condition"] == condition and r["severity"] == severity
                   and r["arm"] == arm]
            row[arm] = f"{sum(r['ok'] for r in sub)}/{len(sub)}" if sub else "—"
        out.append(row)
    return out


def write_csv(path, rows, columns):
    with open(path, "w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=columns, extrasaction="ignore")
        writer.writeheader()
        writer.writerows(rows)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", default=str(HERE / "results" / "reproduced"))
    parser.add_argument("--models", default=None)
    parser.add_argument("--max-bases", type=int, default=0)
    parser.add_argument("--tune-bases", type=int, default=4)
    args = parser.parse_args(argv)
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    wx, identity = make_wechat(args.models)
    wx.detectAndDecode(np.full((64, 64), 255, np.uint8))
    items = build_items(args.max_bases, args.tune_bases)
    rows = []
    for index, item in enumerate(items, 1):
        for result in evaluate_item(item, wx):
            rows.append({**item, "gray": None, "scope": item["scope"], **result})
        if index % 25 == 0 or index == len(items):
            print(f"[{index}/{len(items)}]", flush=True)
    validation = [r for r in rows if r["scope"] in ("heldout", "reference")]
    columns = ["dataset", "base", "condition", "severity", "scope", "arm", "ok",
               "inverted", "text", "preprocess_ms", "decode_ms", "total_ms"]
    write_csv(out / "per_image.csv", validation, columns)
    conditions = by_condition(validation)
    write_csv(out / "by_condition_validation.csv", conditions,
              ["condition", "severity"] + ARMS)
    metrics = {"created": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
               "validation": aggregate(validation), "all": aggregate(rows),
               "by_condition_validation": conditions,
               "frozen_equalize": DEFAULT_EQUALIZE,
               "backup": "Paper 2 Sauvola, window=2xSize, k=0.2, R=128, open3"}
    (out / "metrics.json").write_text(json.dumps(metrics, ensure_ascii=False, indent=2),
                                      encoding="utf-8")
    (out / "run_meta.json").write_text(json.dumps({
        "python": sys.version, "platform": platform.platform(),
        "opencv": cv2.__version__, "numpy": np.__version__,
        "wechat_model_identity": identity, "n_items": len(items),
        "retained_arms": ARMS, "argv": sys.argv,
        "data_sha256": {f"{r['dataset']}/{r['base']}/{r['condition']}/{r['severity']}":
                        hashlib.sha256(r["gray"].tobytes()).hexdigest()
                        for r in items},
    }, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"validation rows={len(validation)} -> {out}", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
