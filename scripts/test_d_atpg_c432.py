"""Regression test for c432 D-search coverage, telemetry, and XOR branches."""
import json
import subprocess
import sys
import tempfile
from pathlib import Path


def main():
    executable, bench = (Path(arg).resolve() for arg in sys.argv[1:3])
    with tempfile.TemporaryDirectory(prefix="fatag-d-c432-") as directory:
        text = Path(directory) / "c432.txt"
        companion = Path(directory) / "c432.json"
        subprocess.check_call([str(executable), str(bench), "--algorithm", "d",
                               "--no-drop", "--out", str(text), "--json", str(companion)])
        report = json.loads(companion.read_text())
        assert report["faults"]["collapsed"] == 524
        assert report["atpg"]["detected"] >= 519
        assert report["atpg"]["detected"] + report["atpg"]["undetectable"] + \
            report["atpg"]["aborted"] == 524
        rows = {row["fault_id"]: row for row in report["detection_table"]}
        for identifier, gate in (("F402", "332"), ("F404", "333"), ("F472", "379")):
            row = rows[identifier]
            assert row["status"] == "Detected", identifier
            assert row["search"]["attempted"] and row["search"]["status"] == "Detected", identifier
            assert not row["search"]["trace_truncated"], identifier
            assert any(choice["frontier"] == "D" and choice["gate"] == gate
                       for choice in row["search"]["frontier_trace"]), identifier
        for row in rows.values():
            search = row["search"]
            assert search["backtracks"] <= 1000, row["fault_id"]
            assert search["termination_reason"], row["fault_id"]
        print("c432 D search reaches >=99% and traces F402, F404, F472")


if __name__ == "__main__":
    main()
