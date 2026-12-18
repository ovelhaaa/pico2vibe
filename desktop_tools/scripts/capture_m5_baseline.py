"""Summarize frozen M4.1 Studio baseline metrics and WAV SHA256 hashes.

Usage: python desktop_tools/scripts/capture_m5_baseline.py BEFORE_DIR OUTPUT_CSV
"""
import array
import csv
import hashlib
import math
from pathlib import Path
import struct
import sys


def wav_stats(path: Path):
    raw = path.read_bytes()
    if raw[:4] != b"RIFF" or raw[8:12] != b"WAVE":
        raise ValueError(f"Not RIFF WAVE: {path}")
    offset = 12
    data = None
    while offset + 8 <= len(raw):
        tag, size = struct.unpack_from("<4sI", raw, offset)
        payload = raw[offset + 8:offset + 8 + size]
        if tag == b"data":
            data = payload
            break
        offset += 8 + size + (size & 1)
    if data is None:
        raise ValueError(f"Missing data chunk: {path}")
    samples = array.array("f")
    samples.frombytes(data)
    if sys.byteorder != "little":
        samples.byteswap()
    n = len(samples)
    rms = math.sqrt(sum(v * v for v in samples) / n) if n else 0.0
    peak = max((abs(v) for v in samples), default=0.0)
    return rms, peak, hashlib.sha256(raw).hexdigest()


def load_kv_csv(path: Path):
    with path.open(newline="", encoding="utf-8") as f:
        return {r["metric"]: float(r["value"]) for r in csv.DictReader(f)}


def collect_dir_rows(folder: Path, quality: str, sr: int):
    rows = []
    for idx in range(12):
        pdir = folder / f"factory_{idx}"
        if not pdir.exists():
            continue
        summary = load_kv_csv(pdir / "metrics" / "summary.csv")
        guitar_rms, guitar_peak, guitar_sha = wav_stats(pdir / "signals" / "guitar_like_out.wav")
        _, _, sweep_sha = wav_stats(pdir / "signals" / "log_sweep_out.wav")
        _, _, imp_sha = wav_stats(pdir / "signals" / "impulse_out.wav")
        _, _, sine0_sha = wav_stats(pdir / "signals" / "sine_+0dB_out.wav")
        rows.append([
            quality,
            f"factory_{idx}",
            str(sr),
            "1",
            f"{guitar_rms:.6f}",
            f"{guitar_peak:.6f}",
            f"{summary.get('deepest_tracked_notch_db', 0.0):.6f}",
            f"{summary.get('tracked_notch_span_oct', 0.0):.6f}",
            f"{summary.get('tracked_notch_count', 0.0):.0f}",
            f"{summary.get('worst_thd_db', -120.0):.6f}",
            f"{summary.get('guitar_side_to_mid_db', -120.0):.6f}",
            f"{summary.get('guitar_mono_fold_db', -120.0):.6f}",
            f"{summary.get('guitar_lr_correlation', 0.0):.6f}",
            guitar_sha,
            sweep_sha,
            imp_sha,
            sine0_sha,
        ])
    return rows


def main():
    header = [
        "quality", "preset", "sample_rate_hz", "seed",
        "guitar_rms", "guitar_peak", "deepest_sweep_notch_db",
        "sweep_notch_span_oct", "sweep_notch_count", "worst_thd_db",
        "guitar_side_to_mid_db", "guitar_mono_fold_db", "guitar_lr_correlation",
        "guitar_out_sha256", "sweep_out_sha256", "impulse_out_sha256", "sine_0db_out_sha256"
    ]
    if len(sys.argv) == 6 and sys.argv[1] == "--append":
        out_csv = Path(sys.argv[2])
        folder = Path(sys.argv[3])
        quality = sys.argv[4]
        sr = int(sys.argv[5])
        existing = []
        if out_csv.exists():
            with out_csv.open(newline="", encoding="utf-8") as f:
                r = list(csv.reader(f))
                if r:
                    header = r[0]
                    existing = r[1:]
        new_rows = collect_dir_rows(folder, quality, sr)
        with out_csv.open("w", newline="", encoding="utf-8") as f:
            w = csv.writer(f)
            w.writerow(header)
            w.writerows(existing + new_rows)
        print(f"Appended {len(new_rows)} rows to {out_csv} (total {len(existing) + len(new_rows)})")
        return

    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    before_dir = Path(sys.argv[1])
    out_csv = Path(sys.argv[2])
    out_csv.parent.mkdir(parents=True, exist_ok=True)

    rows = []
    for quality_dir in sorted(p for p in before_dir.iterdir() if p.is_dir() and (p / "factory_0").exists()):
        rows.extend(collect_dir_rows(quality_dir, quality_dir.name, 44100))

    with out_csv.open("w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(header)
        w.writerows(rows)
    print(f"Wrote {len(rows)} baseline rows to {out_csv}")


if __name__ == "__main__":
    main()
