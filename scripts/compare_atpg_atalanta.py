"""Compare ATPG summaries and cross-simulate Atalanta's vectors with FaTA-G.

Atalanta uses FAN and its own fault model. Counts are compared, but vector
identity and individual fault IDs are not assumed to match.
"""
import argparse
import json
import re
import subprocess
import tempfile
from pathlib import Path


def run(command, timeout):
    done = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          universal_newlines=True, timeout=timeout, check=False)
    if done.returncode:
        raise RuntimeError(f"{' '.join(map(str, command))} failed:\n{done.stdout[-2000:]}")
    return done.stdout


def field(text, label):
    match = re.search(r"^\s*" + re.escape(label) + r"\s*:\s*([0-9.]+)", text, re.M)
    if not match:
        raise RuntimeError(f"Atalanta omitted {label}")
    return float(match.group(1))


def compare(fatag, atalanta, bench, directory, time_limit, algorithm):
    name = bench.stem
    report = directory / f"{name}.json"
    run([str(fatag), str(bench), "--algorithm", algorithm,
         "--time-limit", str(time_limit),
         "--out", str(directory / f"{name}.txt"), "--json", str(report)], time_limit * 4 + 30)
    own = json.loads(report.read_text())
    atalanta_test = directory / f"{name}.test"
    output = run([str(atalanta), "-r", "0", "-N", "-b", "1000", "-B", "0",
                  "-s", "1", "-t", str(atalanta_test), str(bench)], 120)
    vectors = re.findall(r"^\s*\d+:\s+([01Xx]+)\s+[01Xx]+\s*$",
                         atalanta_test.read_text(), re.M)
    if not vectors:
        raise RuntimeError(f"Atalanta test file for {name} has no vectors")
    vecfile = directory / f"{name}.vec"
    vecfile.write_text("\n".join(vectors) + "\n")
    cross = directory / f"{name}-atalanta-vectors.json"
    run([str(fatag), str(bench), "--mode", "faultsim", "--vectors", str(vecfile),
         "--out", str(directory / f"{name}-atalanta-vectors.txt"),
         "--json", str(cross)], 120)
    cross_result = json.loads(cross.read_text())
    counts = [own["faults"]["collapsed"], int(field(output, "Number of collapsed faults"))]
    print(f"{name:8} {algorithm:5} faults {counts[0]}/{counts[1]}  "
          f"FaTA-G D/U/A {own['atpg']['detected']}/{own['atpg']['undetectable']}/"
          f"{own['atpg']['aborted']}  FC {own['coverage']['fc']:.2f}%  "
          f"Atalanta FC {field(output, 'Fault coverage'):.3f}%  "
          f"Atalanta vectors simulated here {cross_result['coverage']['fc']:.2f}%")
    return counts[0] == counts[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fatag", type=Path)
    parser.add_argument("atalanta", type=Path)
    parser.add_argument("benchmarks", nargs="+", type=Path)
    parser.add_argument("--time-limit", type=float, default=60)
    parser.add_argument("--algorithm", choices=("d", "podem", "fan"), default="podem")
    args = parser.parse_args()
    fatag, atalanta = args.fatag.resolve(), args.atalanta.resolve()
    benches = [p.resolve() for p in args.benchmarks]
    with tempfile.TemporaryDirectory(prefix="fatag-atpg-compare-") as temp:
        equal = [compare(fatag, atalanta, p, Path(temp), args.time_limit,
                         args.algorithm) for p in benches]
    if not all(equal):
        raise RuntimeError("collapsed fault counts differ; coverage figures may use different lists")


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, subprocess.TimeoutExpired) as error:
        raise SystemExit(str(error))
