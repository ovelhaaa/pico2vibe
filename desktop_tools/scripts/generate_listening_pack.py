"""Generate a reproducible offline M5.1 blind listening comparison pack.

Note: Generating a listening pack does NOT constitute performing a human
listening evaluation. Record actual audition findings separately only after
real human listening occurs.
"""
import argparse
import hashlib
import json
from pathlib import Path
import random
import shutil
import subprocess
import zipfile
import tempfile

REPO_ROOT = Path(__file__).resolve().parents[2]
MANIFEST_PATH = REPO_ROOT / "desktop_tools" / "calibrations" / "optical_calibrations.json"
DEFAULT_USER_AUDIO = REPO_ROOT / "desktop_tools" / "user_audio"


def load_calibrations():
    if not MANIFEST_PATH.exists():
        raise FileNotFoundError(f"Authoritative calibration manifest not found: {MANIFEST_PATH}")
    data = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))
    return data, {c["candidate_id"]: c for c in data["candidates"]}


def build_score_sheet(n_candidates: int, group: str, set_mode: str) -> str:
    cols = ["A_dry"] + [f"candidate_{i:02d}" for i in range(1, n_candidates + 1)]
    header = "| Criterion | " + " | ".join(cols) + " | Notes |"
    sep = "| --- | " + " | ".join(["---"] * len(cols)) + " | --- |"
    criteria = [
        "Low-frequency pulse (1..5)",
        "Perceived swirl (1..5)",
        "Throb / pulse pocket (1..5)",
        "Clarity / chord articulation (1..5)",
        "Motion smoothness (1..5)",
        "Treble harshness (1=harsh .. 5=smooth)",
        "Bass preservation (1..5)",
        "Pick attack preservation (1..5)",
        "Vintage Uni-Vibe character (1..5)",
        "Stereo depth / width (1..5)",
        "Overall musical preference rank (1=best)",
    ]
    rows = "\n".join(
        "| " + c + " | - | " + " | ".join([""] * n_candidates) + " | |"
        for c in criteria
    )
    return (
        "# M5.1 Blind Listening Evaluation Score Sheet\n\n"
        "Status: **Not yet evaluated by human listening.**\n\n"
        f"- Listening set: `{set_mode}`\n"
        f"- Control group: `{group}`\n"
        "- Listener: __________________   Date: __________   Playback chain: ______________________\n\n"
        "Instructions: Audition the `blind/<signal>/` folders using `desktop_tools/listening/index.html`\n"
        "or a gapless DAW comparison track. Do NOT inspect `answer_key.json` until scoring is complete.\n\n"
        f"{header}\n{sep}\n{rows}\n"
    )


def build_instructions(set_mode: str, group: str, seed: int, blind: bool) -> str:
    if not blind:
        return f"""# Named listening pack

Set `{set_mode}`, group `{group}`. Open desktop_tools/listening/index.html and
select this directory. Compare the named tracks in named/level_matched or
named/raw and export the evaluation as JSON. See manifest.json for metadata.
"""

    return f"""# M5.1 Offline Blind Listening Instructions

## Pack Summary
- **Listening set**: `{set_mode}`
- **Control group**: `{group}`
- **Blind shuffle seed**: `{seed}` (distinct randomized candidate order per source signal)
- **Level matching**: Integrated ITU-R BS.1770-4 loudness (LUFS) with automatic RMS fallback on signals shorter than 400 ms or silent signals, plus a group-common `-1.0 dBFS` peak headroom trim (zero per-candidate limiting).

## Folder Layout
- `named/raw/<signal>/`: Unmatched native-sample-rate renders with explicit condition names.
- `named/level_matched/<signal>/`: Level-matched renders with identical analysis windows and common peak headroom.
- `blind/<signal>/`: Blind audition folders containing `00_dry_reference.wav` and `candidate_01.wav ...` (no identity tags or metadata).
- `blind_manifest.json`: Identity-free manifest for loading into `desktop_tools/listening/index.html`.
- `manifest.json`: Complete non-blind metadata, sample rates, channel counts, LUFS/RMS gains, and calibration fingerprints.
- `answer_key.json`: Blind-to-condition mapping (open only AFTER completing `listening_score_sheet.md` or JSON export).
- `audio-comparison.csv` & `listening-levels.csv`: Machine-readable objective and level-matching telemetry.

## Quick Audition Workflow
1. Open `desktop_tools/listening/index.html` in a modern browser (Chromium/Edge/Firefox).
2. Click **Load Listening Pack Folder** and select this directory.
3. Choose a signal, leave **Blind Mode** ON, switch seamlessly between `00_dry_reference` and `candidate_01..N` using number keys or buttons, set loop bounds if desired, and score each candidate.
4. Click **Export Evaluation JSON**, then optionally reveal `answer_key.json`.
"""


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--exe", default="build/m5-1/desktop/m5_audio_compare.exe", help="Path to m5_audio_compare")
    ap.add_argument("--out-dir", default="build/m5-1/listening_pack", help="Output pack directory (gitignored)")
    ap.add_argument("--in-dir", "--user-di-dir", dest="user_di_dir", default="", help="Optional directory containing user dry DI WAVs")
    ap.add_argument("--set", dest="set_mode", choices=["musical", "scientific", "both"], default="musical")
    ap.add_argument("--group", default="classic_pulse",
                    choices=["classic_pulse", "slow_deep", "medium_pulse", "fast_rotary", "vibrato", "clean_shallow"])
    ap.add_argument("--sample-rate", type=int, default=44100, help="Sample rate for synthetic probes")
    ap.add_argument("--cand-id", default="cand_b_m5", help="Authoritative Candidate B ID from optical_calibrations.json")
    ap.add_argument("--cand-bias-region", default="", help="Optional override 'lampBias intensityBias lampDrive regionPower'")
    ap.add_argument("--blind", action="store_true", help="Generate blind/ audition directory, blind_manifest.json, and answer_key.json")
    ap.add_argument("--seed", type=int, default=42, help="Deterministic RNG seed for per-signal blind shuffling")
    ap.add_argument("--minimal-signals", action="store_true", help="Generate compact synthetic probe set for fast tests")
    ap.add_argument("--di-only", action="store_true", help="Process only user DI WAVs without synthetic probes")
    ap.add_argument("--synth-only", action="store_true", help="Generate only synthetic probes")
    ap.add_argument("--zip", action="store_true", help="Also package listening pack into <out_dir>.zip")
    args = ap.parse_args()

    manifest_root, cal_by_id = load_calibrations()
    if args.cand_id not in cal_by_id and not args.cand_bias_region:
        raise ValueError(f"Unknown --cand-id '{args.cand_id}' in {MANIFEST_PATH}")

    di_dir = Path(args.user_di_dir) if args.user_di_dir else None
    if di_dir is not None:
        if not di_dir.exists() or not di_dir.is_dir():
            raise FileNotFoundError(f"User DI directory does not exist: {di_dir}")
    elif not args.synth_only and DEFAULT_USER_AUDIO.is_dir():
        has_wav = any(p.suffix.lower() == ".wav" for p in DEFAULT_USER_AUDIO.iterdir() if p.is_file())
        if has_wav:
            di_dir = DEFAULT_USER_AUDIO

    requested = Path(args.out_dir).absolute()
    if requested.is_symlink():
        raise ValueError("Destination must not be a symlink")
    out_dir = requested.resolve()
    archive = out_dir.parent / (out_dir.name + ".zip")
    protected = [DEFAULT_USER_AUDIO.resolve()]
    if di_dir:
        protected.append(di_dir.resolve())
    for dest in [out_dir] + ([archive] if args.zip else []):
        if dest in (REPO_ROOT, Path.cwd().resolve()) or dest in REPO_ROOT.parents or dest in Path.cwd().resolve().parents:
            raise ValueError(f"Unsafe destination: {dest}")
        if any(dest == src or src in dest.parents or dest in src.parents for src in protected):
            raise ValueError("Input and destination overlap")
    if out_dir.exists():
        if not out_dir.is_dir() or any(out_dir.iterdir()):
            raise ValueError("Choose a new or empty output directory to preserve existing files")
    if args.zip and (archive.exists() or archive.is_symlink()):
        raise ValueError(f"Archive already exists: {archive}")
    out_dir.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".listening-", dir=out_dir.parent) as temp:
        stage_dir = Path(temp) / "pack"
        stage_dir.mkdir()
        generate(args, manifest_root, di_dir, stage_dir)
        if args.zip:
            staged_zip = Path(temp) / "pack.zip"
            with zipfile.ZipFile(staged_zip, "w", compression=zipfile.ZIP_DEFLATED) as zf:
                for item in sorted(stage_dir.rglob("*")):
                    if item.is_file():
                        zf.write(item, arcname=str(Path(out_dir.name) / item.relative_to(stage_dir)))
        if out_dir.exists():
            out_dir.rmdir()  # succeeds only for an empty directory
        stage_dir.rename(out_dir)
        if args.zip:
            with staged_zip.open("rb") as src, archive.open("xb") as dst:
                shutil.copyfileobj(src, dst)
            print(f"Packaged ZIP archive: {archive}")
    print(f"Generated M5.1 listening pack in {out_dir}")


def generate(args, manifest_root, di_dir, stage_dir):
    named_dir = stage_dir / "named"
    cmd = [
        args.exe,
        "--out-csv", str(stage_dir / "audio-comparison.csv"),
        "--levels-csv", str(stage_dir / "listening-levels.csv"),
        "--wav-out-dir", str(named_dir),
        "--sample-rate", str(args.sample_rate),
        "--set", args.set_mode,
        "--group", args.group,
        "--cand-id", args.cand_id,
    ]
    if args.cand_bias_region:
        cmd.extend(["--cand-bias-region", args.cand_bias_region])
    if di_dir is not None:
        cmd.extend(["--user-di-dir", str(di_dir)])
    if args.minimal_signals:
        cmd.append("--minimal-signals")
    if args.di_only:
        cmd.append("--di-only")
    if args.synth_only:
        cmd.append("--synth-only")

    subprocess.run(cmd, check=True)

    pack_meta = json.loads((named_dir / "pack_meta.json").read_text(encoding="utf-8"))
    (named_dir / "pack_meta.json").unlink()

    # Bind evaluations to the actual audio, metadata and order without revealing names.
    digest = hashlib.sha256(json.dumps([pack_meta, args.seed, args.blind], sort_keys=True).encode())
    for wav in sorted(named_dir.rglob("*.wav")):
        digest.update(wav.relative_to(named_dir).as_posix().encode())
        with wav.open("rb") as stream:
            for chunk in iter(lambda: stream.read(1024 * 1024), b""):
                digest.update(chunk)
    pack_id = digest.hexdigest()
    full_manifest = {
        "listening_pack_id": pack_id, "schema_version": "pico2vibe.listening_pack_manifest.v1",
        "set_mode": args.set_mode,
        "group": args.group,
        "blind_seed": args.seed,
        "calibration_manifest_version": manifest_root.get("schema_version"),
        "default_candidate_b_id": args.cand_id,
        "signals": pack_meta["signals"],
    }
    (stage_dir / "manifest.json").write_text(json.dumps(full_manifest, indent=2), encoding="utf-8")

    n_cand_max = 0
    if args.blind:
        blind_root = stage_dir / "blind"
        blind_raw_root = stage_dir / "blind_raw"
        blind_root.mkdir(parents=True, exist_ok=True)
        blind_raw_root.mkdir(parents=True, exist_ok=True)
        matched_root = named_dir / "level_matched"
        raw_root = named_dir / "raw"
        key_map = {}
        blind_signals = []

        for sig_meta in pack_meta["signals"]:
            sig_name = sig_meta["signal"]
            sig_dir = matched_root / sig_name
            sig_raw_dir = raw_root / sig_name
            variants = [p for p in sorted(sig_dir.glob("*.wav")) if not p.stem.startswith("A_dry")]
            n_cand_max = max(n_cand_max, len(variants))
            # Distinct reproducible shuffle per signal using seed + signal hash
            sig_hash = int.from_bytes(hashlib.sha256(sig_name.encode("utf-8")).digest()[:8], "little")
            sig_rng = random.Random(args.seed ^ sig_hash)
            shuffled = list(variants)
            sig_rng.shuffle(shuffled)

            dst_sig = blind_root / sig_name
            dst_raw_sig = blind_raw_root / sig_name
            dst_sig.mkdir(parents=True, exist_ok=True)
            dst_raw_sig.mkdir(parents=True, exist_ok=True)
            dry_src = sig_dir / "A_dry.wav"
            dry_raw_src = sig_raw_dir / "A_dry.wav"
            if dry_src.exists():
                shutil.copy2(dry_src, dst_sig / "00_dry_reference.wav")
            if dry_raw_src.exists():
                shutil.copy2(dry_raw_src, dst_raw_sig / "00_dry_reference.wav")

            mapping = {}
            blind_candidates = []
            for idx, src in enumerate(shuffled, 1):
                label = f"candidate_{idx:02d}"
                fname = f"{label}.wav"
                shutil.copy2(src, dst_sig / fname)
                raw_src = sig_raw_dir / src.name
                if raw_src.exists():
                    shutil.copy2(raw_src, dst_raw_sig / fname)
                mapping[fname] = src.stem
                blind_candidates.append({
                    "id": label,
                    "file": f"blind/{sig_name}/{fname}",
                    "raw_file": f"blind_raw/{sig_name}/{fname}",
                })

            key_map[sig_name] = mapping
            blind_signals.append({
                "signal": sig_name,
                "synthetic": sig_meta["synthetic"],
                "sample_rate_hz": sig_meta["sample_rate_hz"],
                "channels": sig_meta["channels"],
                "sample_count": sig_meta["sample_count"],
                "dry_file": f"blind/{sig_name}/00_dry_reference.wav",
                "raw_dry_file": f"blind_raw/{sig_name}/00_dry_reference.wav",
                "candidates": blind_candidates,
            })

        answer_key = {
            "listening_pack_id": pack_id, "schema_version": "pico2vibe.listening_answer_key.v1",
            "seed": args.seed,
            "set_mode": args.set_mode,
            "group": args.group,
            "signals": key_map,
        }
        (stage_dir / "answer_key.json").write_text(json.dumps(answer_key, indent=2), encoding="utf-8")

        blind_manifest = {
            "listening_pack_id": pack_id, "schema_version": "pico2vibe.listening_blind_manifest.v1",
            "set_mode": args.set_mode,
            "group": args.group,
            "blind_seed": args.seed,
            "signals": blind_signals,
        }
        (stage_dir / "blind_manifest.json").write_text(json.dumps(blind_manifest, indent=2), encoding="utf-8")
        (stage_dir / "listening_score_sheet.md").write_text(
            build_score_sheet(n_cand_max, args.group, args.set_mode), encoding="utf-8"
        )

    (stage_dir / "LISTENING_INSTRUCTIONS.md").write_text(
        build_instructions(args.set_mode, args.group, args.seed, args.blind), encoding="utf-8"
    )

if __name__ == "__main__":
    main()
