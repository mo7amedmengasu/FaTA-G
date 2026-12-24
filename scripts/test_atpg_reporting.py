"""End-to-end c17 report consistency checks for the provisional JSON schema."""
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path


def main():
    executable, bench = map(lambda value: Path(value).resolve(), sys.argv[1:3])
    with tempfile.TemporaryDirectory(prefix="fatag-report-test-") as directory:
        text = Path(directory) / "report.txt"
        companion = Path(directory) / "report.json"
        subprocess.check_call([str(executable), str(bench), "--out", str(text),
                               "--json", str(companion)])
        report = json.loads(companion.read_text())
        printed = text.read_text()
        circuit, faults, atpg, coverage = (report[k] for k in
                                           ("circuit", "faults", "atpg", "coverage"))
        assert ((circuit["primary_inputs"], circuit["primary_outputs"], circuit["gates"],
                 circuit["nets"], circuit["lines"], circuit["levels_max_depth"]) ==
                (5, 2, 6, 11, 17, 3))
        assert ((faults["uncollapsed"], faults["collapsed"], faults["collapsed_sa0"],
                 faults["collapsed_sa1"]) == (34, 22, 11, 11))
        assert faults["uncollapsed"] == 2 * circuit["lines"]
        assert circuit["nets"] == circuit["primary_inputs"] + circuit["gates"]
        assert sum(circuit["gate_types"].values()) == circuit["gates"]
        assert atpg["detected"] + atpg["undetectable"] + atpg["aborted"] == faults["collapsed"]
        assert atpg["patterns_after_compaction"] == len(report["vectors"])
        assert atpg["detected"] == len([f for f in report["detection_table"]
                                        if f["status"] == "Detected"])
        assert sum(b["total"] for b in coverage["by_driver_type"].values()) == faults["collapsed"]
        assert sum(b["total"] for b in coverage["by_level"].values()) == faults["collapsed"]
        assert sum(b["detected"] for b in coverage["by_driver_type"].values()) == atpg["detected"]
        assert sum(b["detected"] for b in coverage["by_level"].values()) == atpg["detected"]
        ids = {vector["id"] for vector in report["vectors"]}
        assert len(ids) == len(report["vectors"])
        assert all(re.fullmatch("[01]{5}", vector["bits"]) for vector in report["vectors"])
        assert all(set(fault["detecting_vectors"]) <= ids for fault in report["detection_table"])
        assert all(fault["search"]["termination_reason"] for fault in report["detection_table"])
        for name, value in (("Faults detected", atpg["detected"]),
                            ("Undetectable", atpg["undetectable"]),
                            ("Aborted", atpg["aborted"])):
            assert re.search(r"^\s*" + name + r"\s*:\s*" + str(value) + r"$", printed, re.M)
        assert "Fault coverage (FC) : {:.2f}%".format(coverage["fc"]) in printed
        print("c17 text and JSON reports are internally consistent")


if __name__ == "__main__":
    main()
