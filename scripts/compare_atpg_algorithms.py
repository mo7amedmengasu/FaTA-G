"""Run D-cube search and PODEM with identical ATPG settings."""
import argparse
import json
import subprocess
import tempfile
import time
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("benchmarks", nargs="+", type=Path)
    parser.add_argument("--time-limit", default="60")
    parser.add_argument("--backtrack-limit", default="1000")
    parser.add_argument("--seed", default="1")
    args = parser.parse_args()
    executable = args.executable.resolve()
    print("Circuit Algorithm D/U/A FC TC AE Decisions Backtracks Before/After CPU Wall", flush=True)
    with tempfile.TemporaryDirectory(prefix="fatag-algorithms-") as directory:
        for bench in args.benchmarks:
            for algorithm in ("d", "podem", "fan"):
                output = Path(directory) / (bench.stem + "-" + algorithm + ".json")
                command = [str(executable), str(bench.resolve()), "--algorithm", algorithm,
                           "--time-limit", args.time_limit,
                           "--backtrack-limit", args.backtrack_limit,
                           "--seed", args.seed, "--sim-algorithm", "sppf",
                           "--out", str(output.with_suffix(".txt")), "--json", str(output)]
                start = time.monotonic()
                subprocess.check_call(command, stdout=subprocess.DEVNULL)
                wall = time.monotonic() - start
                report = json.loads(output.read_text())
                a, c = report["atpg"], report["coverage"]
                fmt = lambda value: "N/A" if value is None else "{:.2f}".format(value)
                print("{} {} {}/{}/{} {} {} {} {} {} {}/{} {:.2f} {:.2f}".format(
                    bench.stem, algorithm, a["detected"], a["undetectable"], a["aborted"],
                    fmt(c["fc"]), fmt(c["tc"]), fmt(c["ae"]), a["decisions"],
                    a["backtracks"], a["patterns_before_compaction"],
                    a["patterns_after_compaction"], a["cpu_seconds"], wall), flush=True)


if __name__ == "__main__":
    main()
