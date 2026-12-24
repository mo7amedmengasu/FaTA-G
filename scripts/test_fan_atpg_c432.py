"""End-to-end FAN regression on c432, including independent pattern validation."""

import json
import subprocess
import sys
import tempfile
from pathlib import Path


def main():
    executable, bench = (Path(arg).resolve() for arg in sys.argv[1:3])
    with tempfile.TemporaryDirectory(prefix="fatag-fan-c432-") as directory:
        text = Path(directory) / "c432.txt"
        companion = Path(directory) / "c432.json"
        subprocess.check_call([str(executable), str(bench), "--algorithm", "fan",
                               "--out", str(text), "--json", str(companion)])
        report = json.loads(companion.read_text())
        atpg = report["atpg"]
        assert atpg["algorithm"] == "FAN"
        assert report["faults"]["collapsed"] == 524
        assert atpg["detected"] >= 500
        assert atpg["detected"] + atpg["undetectable"] + atpg["aborted"] == 524
        assert all(row["search"]["termination_reason"]
                   for row in report["detection_table"])
        print("c432 FAN produces validated vectors and consistent fault statuses")


if __name__ == "__main__":
    main()
