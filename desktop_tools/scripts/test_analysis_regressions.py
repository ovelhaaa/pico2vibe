"""Black-box regression checks for the M5.1 analysis executables."""
import csv
from pathlib import Path
import subprocess
import sys
import tempfile


def check_topology(exe, root):
    def render(name, *args):
        dest = root / name
        subprocess.run([exe, "--out-dir", dest, "--levels-db", "-18",
                        "--sweep-seconds", "1", *args], check=True)
        return (dest / "classic/signals/guitar_like_out.wav").read_bytes()

    studio = render("studio", "--variant", "studio")
    switch = ("--variant", "reference", "--variant", "studio")
    assert render("switched", *switch) == studio
    single = render("single", "--topology", "reference", *switch)
    assert single != studio
    assert render("explicit", "--variant", "studio", "--topology", "reference") == single


def check_grid(exe, root):
    # A directory at the filename fails even when the tests run as root.
    (root / "extended_grid.csv").mkdir()
    result = subprocess.run([exe, "--mode", "extended-grid", "--out-dir", root],
                            capture_output=True, text=True)
    assert result.returncode != 0 and "extended_grid.csv" in result.stderr, result


def check_notches(exe, root):
    output = root / "summary.csv"
    subprocess.run([exe, "--out-csv", output, "--confidence-csv", root / "confidence.csv",
                    "--coverage-csv", root / "coverage.csv", "--trace-csv", root / "trace.csv"],
                   check=True)
    # Compare the upper notch only, independent of the branch numbering.
    def depths(path):
        with path.open(encoding="utf-8") as stream:
            return {(r["case_id"], r["domain"]): float(r["avg_depth_db"])
                    for r in csv.DictReader(stream)
                    if r["case_id"] in ("studio_classic_1hz", "studio_classic_std_1hz",
                                        "ref_classic_win_1hz") and float(r["median_hz"]) > 100}

    baseline = Path(__file__).resolve().parents[2] / "docs/regression/m5-1/notch-branch-summary.csv"
    expected, actual = depths(baseline), depths(output)
    assert len(expected) == 6 and actual.keys() == expected.keys()
    for key, depth in expected.items():
        assert abs(actual[key] - depth) < 0.03, (key, actual[key], depth)


if __name__ == "__main__":
    checks = {"topology": check_topology, "grid": check_grid, "notches": check_notches}
    with tempfile.TemporaryDirectory() as tmp:
        checks[sys.argv[1]](sys.argv[2], Path(tmp))
