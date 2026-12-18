"""Generate an offline M5 controlled A/B listening pack with optional blind ordering.

Note: Generating a listening pack does NOT constitute performing a human
listening evaluation. Record actual audition findings separately only after
real listening occurs.
"""
import argparse
import csv
import json
from pathlib import Path
import random
import shutil
import subprocess
import sys


TEMPLATE_MD = """# M5 Listening Evaluation Sheet (Blank Template)

Status: **Not yet evaluated by human listening.**

Date: __________   Listener: __________   Playback chain: __________________________

Instructions: Compare loudness-matched pairs/sets at comfortable calibrated monitor level
without peaking. Focus on dynamic sweep feel, phase depth, and guitar/chord musicality.

## Evaluation Criteria (Rate 1 = poor / unnatural ... 5 = convincing / musical, or note preference)

| Criterion | A_dry | Blind_1 | Blind_2 | Blind_3 | Blind_4 | Notes |
| --- | --- | --- | --- | --- | --- | --- |
| Low-frequency pulse | - | | | | | |
| Perceived swirl | - | | | | | |
| Throb | - | | | | | |
| Clarity | - | | | | | |
| Motion smoothness | - | | | | | |
| Treble harshness (lower/less is better) | - | | | | | |
| Bass preservation | - | | | | | |
| Attack preservation | - | | | | | |
| Vintage character | - | | | | | |
| Stereo depth | - | | | | | |
| Musical preference rank (1=best) | - | | | | | |
"""


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--exe", default="build/m5/desktop_after/m5_audio_compare.exe", help="Path to m5_audio_compare")
    ap.add_argument("--out-dir", default="build/m5/listening_pack", help="Output directory (should be gitignored)")
    ap.add_argument("--cand-bias-region", default="0.525 0.065 1.0 2.5", help="lampBias intensityBias lampDrive regionPower")
    ap.add_argument("--user-di-dir", default="", help="Optional directory containing user dry DI WAVs")
    ap.add_argument("--blind", action="store_true", help="Also generate randomized blind A/B folders with key")
    ap.add_argument("--seed", type=int, default=42, help="RNG seed for blind shuffling")
    args = ap.parse_args()

    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    cmd = [
        args.exe,
        "--out-dir",
    ]
    cmd = [
        args.exe,
        "--out-csv", str(out_dir / "audio-comparison.csv"),
        "--wav-out-dir", str(out_dir),
        "--cand-bias-region", args.cand_bias_region,
    ]
    if args.user_di_dir:
        cmd.extend(["--user-di-dir", args.user_di_dir])

    subprocess.run(cmd, check=True)
    (out_dir / "listening_evaluation_sheet.md").write_text(TEMPLATE_MD, encoding="utf-8")

    if args.blind:
        rng = random.Random(args.seed)
        blind_root = out_dir / "blind_ab"
        blind_root.mkdir(parents=True, exist_ok=True)
        matched_root = out_dir / "loudness_matched"
        key_map = {}
        for sig_dir in sorted(p for p in matched_root.iterdir() if p.is_dir()):
            variants = [p for p in sorted(sig_dir.glob("*.wav")) if not p.stem.startswith("A_dry")]
            shuffled = list(variants)
            rng.shuffle(shuffled)
            dst_sig = blind_root / sig_dir.name
            dst_sig.mkdir(parents=True, exist_ok=True)
            dry_src = sig_dir / "A_dry.wav"
            if dry_src.exists():
                shutil.copy2(dry_src, dst_sig / "00_dry_reference.wav")
            mapping = {}
            for idx, src in enumerate(shuffled, 1):
                label = f"candidate_{idx}.wav"
                shutil.copy2(src, dst_sig / label)
                mapping[label] = src.stem
            key_map[sig_dir.name] = mapping
        (out_dir / "blind_key.json").write_text(json.dumps(key_map, indent=2), encoding="utf-8")

    print(f"Generated M5 listening pack in {out_dir}")


if __name__ == "__main__":
    main()
