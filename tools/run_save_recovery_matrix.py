#!/usr/bin/env python3
"""Run the compiled save-recovery matrix against synthetic temporary data."""
import argparse
import subprocess
import tempfile
from pathlib import Path

SCENARIOS = (
    "file_start", "file_end", "file_collision", "file_nested_collision",
    "dir_start", "dir_end", "dir_collision", "dir_nested_collision",
    "valid_unicode",
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path, help="compiled test_save_recovery_matrix executable")
    args = parser.parse_args()
    executable = args.executable.resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="sc2-recovery-matrix-") as temporary:
        for version in range(1, 5):
            for scenario in SCENARIOS:
                root = Path(temporary) / f"v{version}-{scenario}"
                subprocess.run([str(executable), str(root), str(version), scenario], check=True)
    print(f"PASS: {len(SCENARIOS) * 4} synthetic recovery cases")


if __name__ == "__main__":
    main()
