"""Automated regression test for generate_listening_pack.py blind guarantees & packaging."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import wave
import zipfile


FORBIDDEN_LEAK_TOKENS = (
    "b_studio_m41",
    "c_ref_m41",
    "d_ref_cand_b",
    "e_studio_cand_b",
    "f_studio_b_region",
    "g_studio_b_refit",
    "cand_a_m41",
    "cand_b_m5",
    "cand_b_region",
    "cand_b_refit",
)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True, help="Path to m5_audio_compare executable")
    args = ap.parse_args()

    repo_root = Path(__file__).resolve().parents[2]
    gen_script = repo_root / "desktop_tools" / "scripts" / "generate_listening_pack.py"

    with tempfile.TemporaryDirectory(prefix="pico2vibe_lp_test_") as tmp:
        tmp_path = Path(tmp)
        di = tmp_path / "di"
        di.mkdir()
        with wave.open(str(di / "pulse,1.wav"), "wb") as wav:
            wav.setparams((1, 2, 48000, 0, "NONE", ""))
            wav.writeframes((b"\x00\x40" + bytes(94)) * 128)
        for group in ("classic_pulse", "slow_deep", "medium_pulse", "fast_rotary", "vibrato", "clean_shallow"):
            dest = tmp_path / group
            subprocess.run([args.exe, "--di-only", "--user-di-dir", str(di), "--group", group,
                            "--cand-id", "cand_a_m41", "--wav-out-dir", str(dest),
                            "--out-csv", str(tmp_path / (group + ".csv"))], check=True)
            signal = json.loads((dest / "pack_meta.json").read_text())["signals"][0]
            records = {c["id"]: c for c in signal["conditions"]}
            raw = dest / "raw" / signal["signal"]
            for a, b in (("B_studio_m41", "E_studio_cand_b"), ("C_ref_m41", "D_ref_cand_b")):
                assert records[a]["fingerprint"] == records[b]["fingerprint"], group
                assert (raw / (a + ".wav")).read_bytes() == (raw / (b + ".wav")).read_bytes(), group

        out1 = tmp_path / "pack1"
        out2 = tmp_path / "pack2"

        # Seed a stale file in out1 before running to confirm stale directories do not leak
        stale_dir = out1 / "blind" / "stale_old_signal"
        stale_dir.mkdir(parents=True, exist_ok=True)
        (stale_dir / "old.wav").write_bytes(b"RIFF0000WAVE")

        cmd1 = [
            sys.executable, str(gen_script),
            "--exe", args.exe,
            "--out-dir", str(out1),
            "--set", "musical",
            "--group", "classic_pulse",
            "--minimal-signals",
            "--synth-only",
            "--blind",
            "--seed", "42",
            "--zip",
        ]
        cmd2 = [
            sys.executable, str(gen_script),
            "--exe", args.exe,
            "--out-dir", str(out2),
            "--set", "musical",
            "--group", "classic_pulse",
            "--minimal-signals",
            "--synth-only",
            "--blind",
            "--seed", "42",
        ]
        for unsafe in (cmd1, cmd2 + ["--in-dir", str(out2.parent)]):
            rejected = subprocess.run(unsafe, cwd=repo_root, capture_output=True)
            assert rejected.returncode and (stale_dir / "old.wav").read_bytes() == b"RIFF0000WAVE"
        out1 = tmp_path / "fresh"
        cmd1[cmd1.index("--out-dir") + 1] = str(out1)
        subprocess.run(cmd1, cwd=str(repo_root), check=True)
        subprocess.run(cmd2, cwd=str(repo_root), check=True)

        assert stale_dir.exists() and not (out1 / "blind/stale_old_signal").exists()

        bm1 = json.loads((out1 / "blind_manifest.json").read_text(encoding="utf-8"))
        bm2 = json.loads((out2 / "blind_manifest.json").read_text(encoding="utf-8"))
        ak1 = json.loads((out1 / "answer_key.json").read_text(encoding="utf-8"))
        ak2 = json.loads((out2 / "answer_key.json").read_text(encoding="utf-8"))
        assert bm1["listening_pack_id"] == ak1["listening_pack_id"]
        assert bm1 == bm2, "blind_manifest.json is not deterministic for seed=42"
        assert ak1 == ak2, "answer_key.json is not deterministic for seed=42"

        # Verify distinct randomized ordering per source signal
        orders = [list(v.values()) for v in ak1["signals"].values()]
        assert len(orders) >= 2, "Expected at least 2 signals in minimal pack"
        assert len({tuple(o) for o in orders}) >= 2, "All signals received identical blind permutation"

        # Verify zero candidate identity leaks in blind outputs and score sheet
        bm_text = (out1 / "blind_manifest.json").read_text(encoding="utf-8").lower()
        sheet_text = (out1 / "listening_score_sheet.md").read_text(encoding="utf-8").lower()
        for tok in FORBIDDEN_LEAK_TOKENS:
            assert tok not in bm_text, f"Identity token '{tok}' leaked into blind_manifest.json"
            assert tok not in sheet_text, f"Identity token '{tok}' leaked into listening_score_sheet.md"

        for sub in ("blind", "blind_raw"):
            assert (out1 / sub).is_dir(), f"Missing {sub} directory"
            for p in (out1 / sub).rglob("*"):
                if p.is_file():
                    low = p.name.lower()
                    for tok in FORBIDDEN_LEAK_TOKENS:
                        assert tok not in low, f"Identity token '{tok}' leaked in filename {p}"
                    if p.suffix.lower() == ".wav":
                        # Check WAV binary content doesn't contain RIFF INFO candidate names either
                        raw_bytes = p.read_bytes()
                        for tok in FORBIDDEN_LEAK_TOKENS:
                            assert tok.encode("ascii") not in raw_bytes, f"Token '{tok}' found inside blind WAV {p}"

        zip_path = out1.with_suffix(".zip")
        assert zip_path.exists(), f"Expected ZIP archive at {zip_path}"
        with zipfile.ZipFile(zip_path, "r") as zf:
            names = zf.namelist()
            assert any(n.endswith("blind_manifest.json") for n in names)
            assert any(n.endswith("answer_key.json") for n in names)

    print("[PASS] listening_pack_manifest_test (determinism, zero leaks, per-signal permutation, safe output, ZIP)")


if __name__ == "__main__":
    main()
