"""Compare D, PODEM, FAN, and Atalanta on every BENCH file in a directory.

Writes resumable JSON and human-readable Markdown/CSV summaries using the
specification's fault coverage (FC), test coverage (TC), and ATPG
effectiveness (AE).
"""

import argparse
import csv
import io
import json
import re
import resource
import subprocess
import sys
import tempfile
from decimal import Decimal, ROUND_HALF_UP
from pathlib import Path


def percentage(numerator, denominator):
    if denominator == 0:
        return None
    value = Decimal(100 * numerator) / Decimal(denominator)
    return float(value.quantize(Decimal("0.01"), rounding=ROUND_HALF_UP))


def coverage(detected, redundant, aborted, collapsed):
    if detected + redundant + aborted != collapsed:
        raise ValueError("fault counts are inconsistent")
    return dict(fc=percentage(detected, collapsed),
                tc=percentage(detected, collapsed - redundant),
                ae=percentage(detected + redundant, collapsed))


def metric_text(value):
    return "N/A" if value is None else f"{value:.2f}"


def metric_percent(value):
    return "N/A" if value is None else f"{value:.2f}%"


def run(command, timeout):
    before = resource.getrusage(resource.RUSAGE_CHILDREN)
    completed = subprocess.run(command, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, universal_newlines=True,
                               timeout=timeout, check=False)
    after = resource.getrusage(resource.RUSAGE_CHILDREN)
    cpu = (after.ru_utime + after.ru_stime) - (before.ru_utime + before.ru_stime)
    if completed.returncode:
        raise RuntimeError(f"exit {completed.returncode}: {completed.stdout[-2000:]}")
    return completed.stdout, cpu


def field(text, label):
    match = re.search(r"^\s*" + re.escape(label) + r"\s*:\s*([0-9.]+)",
                      text, re.MULTILINE)
    if not match:
        raise ValueError(f"Atalanta did not report {label}")
    return float(match.group(1))


def atalanta_result(executable, bench, directory, timeout):
    output, process_cpu = run([
        str(executable), "-r", "0", "-N", "-b", "1000", "-B", "0",
        "-s", "1", "-t", str(directory / "atalanta.test"), str(bench)
    ], timeout)
    collapsed = int(field(output, "Number of collapsed faults"))
    redundant = int(field(output, "Number of identified redundant faults"))
    aborted = int(field(output, "Number of aborted faults"))
    detected = collapsed - redundant - aborted
    if detected < 0:
        raise ValueError("Atalanta fault counts are inconsistent")
    if collapsed:
        fc = field(output, "Fault coverage")
        if abs(fc - 100.0 * detected / collapsed) > 0.001:
            raise ValueError("Atalanta FC does not match its fault counts")
    total = re.search(r"(?ms)^5\. CPU time\s*\n.*?^\s*Total\s*:\s*([0-9.]+)",
                      output)
    if not total:
        raise ValueError("Atalanta did not report total CPU time")
    return dict(collapsed=collapsed, detected=detected, redundant=redundant,
                aborted=aborted, **coverage(detected, redundant, aborted, collapsed),
                cpu_seconds=float(total.group(1)), process_cpu_seconds=process_cpu)


def fatag_result(executable, bench, algorithm, directory, time_limit, timeout):
    report = directory / f"{algorithm}.json"
    _, process_cpu = run([
        str(executable), str(bench), "--algorithm", algorithm,
        "--time-limit", str(time_limit), "--out", str(directory / f"{algorithm}.txt"),
        "--json", str(report)
    ], timeout)
    data = json.loads(report.read_text())
    atpg = data["atpg"]
    collapsed = data["faults"]["collapsed"]
    detected = atpg["detected"]
    redundant = atpg["undetectable"]
    aborted = atpg["aborted"]
    return dict(collapsed=collapsed, detected=detected, redundant=redundant,
                aborted=aborted, **coverage(detected, redundant, aborted, collapsed),
                cpu_seconds=atpg["cpu_seconds"], process_cpu_seconds=process_cpu)


def save(path, contents):
    temp = path.with_name(path.name + ".tmp")
    temp.write_text(contents)
    temp.replace(path)


def render(prefix, results):
    for by_tool in results["benchmarks"].values():
        for data in by_tool.values():
            if "collapsed" in data:
                data.pop("fe", None)
                data.update(coverage(data["detected"], data["redundant"],
                                     data["aborted"], data["collapsed"]))
    save(prefix.with_suffix(".json"), json.dumps(results, indent=2) + "\n")
    rows = []
    for name, results_by_tool in results["benchmarks"].items():
        reference = results_by_tool.get("atalanta", {})
        for algorithm in ("d", "podem", "fan", "sat"):
            own = results_by_tool.get(algorithm, {})
            row = {"benchmark": name, "algorithm": algorithm}
            for title, data in (("fatag", own), ("atalanta", reference)):
                for key in ("collapsed", "detected", "redundant", "aborted",
                            "fc", "tc", "ae", "cpu_seconds", "process_cpu_seconds"):
                    value = data.get(key, "")
                    row[f"{title}_{key}"] = metric_text(value) if key in (
                        "fc", "tc", "ae") and value != "" else value
                row[f"{title}_error"] = data.get("error", "")
            rows.append(row)
    output = io.StringIO()
    writer = csv.DictWriter(output, fieldnames=rows[0].keys(),
                            lineterminator="\n")
    writer.writeheader()
    writer.writerows(rows)
    save(prefix.with_suffix(".csv"), output.getvalue())

    lines = ["# FaTA-G versus Atalanta: all ISCAS'85 BENCH files", "",
             "D = detected, U = proven undetectable, A = aborted, T = D + U + A. "
             "FC = D / T; TC = D / (T - U); AE = (D + U) / T. "
             "All percentages use two decimal half-up rounding; a zero denominator "
             "is N/A.", "",
             f"FaTA-G uses a {results['configuration']['backtrack_limit']}-backtrack "
             f"limit per fault and a {results['configuration']['time_limit_seconds']:g}-second "
             "ATPG CPU budget per run; final simulation, compaction, and reporting can "
             "take additional time. Atalanta uses a 1000-backtrack limit and seed 1, "
             "with its random phase, second FAN phase, and test-pattern compaction "
             "disabled. Atalanta's default X-fill is zero; FaTA-G's is random. "
             "CPU columns show whole-process "
             "user + system CPU time measured by the same external timer. "
             "The CSV also retains each tool's internally reported CPU time.", ""]
    for algorithm, label in (("fan", "FAN"), ("podem", "PODEM"),
                             ("d", "D-algorithm"), ("sat", "SAT")):
        lines += [f"## {label}", "",
                  "| Benchmark | Faults FaTA-G/Atalanta | FaTA-G D/U/A | Atalanta D/U/A | "
                  "FaTA-G FC | Atalanta FC | FaTA-G TC | Atalanta TC | "
                  "FaTA-G AE | Atalanta AE | FaTA-G process CPU s | Atalanta process CPU s |",
                  "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|"]
        for name, by_tool in results["benchmarks"].items():
            own = by_tool.get(algorithm, {})
            reference = by_tool.get("atalanta", {})

            def value(data, key, suffix="", digits=2):
                if key not in data:
                    return "pending" if "error" not in data else "error"
                if key in ("fc", "tc", "ae"):
                    return metric_percent(data[key])
                return f"{data[key]:.{digits}f}{suffix}"

            faults = f"{own.get('collapsed', '—')}/{reference.get('collapsed', '—')}"
            def counts(data):
                if "collapsed" not in data:
                    return "error" if "error" in data else "pending"
                return "/".join(str(data[key]) for key in
                                ("detected", "redundant", "aborted"))

            lines.append("| {} | {} | {} | {} | {} | {} | {} | {} | {} | {} | {} | {} |".format(
                name, faults, counts(own), counts(reference),
                value(own, "fc", "%"), value(reference, "fc", "%"),
                value(own, "tc", "%"), value(reference, "tc", "%"),
                value(own, "ae", "%"), value(reference, "ae", "%"),
                value(own, "process_cpu_seconds", digits=3),
                value(reference, "process_cpu_seconds", digits=3)))
        lines.append("")
    mismatches = [name for name, by_tool in results["benchmarks"].items()
                  if all(tool in by_tool and "collapsed" in by_tool[tool]
                         for tool in ("atalanta", "d", "podem", "fan", "sat"))
                  and (by_tool["atalanta"]["collapsed"] != by_tool["d"]["collapsed"]
                       or by_tool["d"]["collapsed"] != by_tool["podem"]["collapsed"]
                       or by_tool["d"]["collapsed"] != by_tool["fan"]["collapsed"])]
    if mismatches:
        lines += ["Collapsed fault counts differ on: " + ", ".join(mismatches) +
                  ". Coverage percentages use each tool's own fault list.", ""]
    errors = [(name, tool, data["error"])
              for name, by_tool in results["benchmarks"].items()
              for tool, data in by_tool.items() if "error" in data]
    if errors:
        lines += ["## Run errors", ""]
        lines += [f"- {name} {tool}: {error}" for name, tool, error in errors]
        lines.append("")
    save(prefix.with_suffix(".md"), "\n".join(lines))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fatag", type=Path)
    parser.add_argument("atalanta", type=Path)
    parser.add_argument("benchmarks", type=Path)
    parser.add_argument("--output", type=Path,
                        default=Path("reports/all_benchmarks_atpg_comparison"))
    parser.add_argument("--time-limit", type=float, default=60)
    parser.add_argument("--atalanta-timeout", type=float, default=1800)
    parser.add_argument("--rerun", action="store_true",
                        help="discard cached measurements and run every tool again")
    args = parser.parse_args()
    fatag, atalanta = args.fatag.resolve(), args.atalanta.resolve()
    benches = sorted(args.benchmarks.resolve().glob("*.bench"))
    if not benches:
        parser.error("no .bench files found")
    prefix = args.output.resolve()
    prefix.parent.mkdir(parents=True, exist_ok=True)
    metadata = {"fatag": str(fatag), "atalanta": str(atalanta),
                "benchmarks": str(args.benchmarks.resolve()),
                "time_limit_seconds": args.time_limit,
                "atalanta_timeout_seconds": args.atalanta_timeout,
                "backtrack_limit": 1000, "seed": 1}
    summary = prefix.with_suffix(".json")
    if summary.exists():
        results = json.loads(summary.read_text())
        if results["configuration"] != metadata:
            parser.error("existing comparison has different settings; choose another --output")
    else:
        results = {"configuration": metadata, "benchmarks": {}}
    if args.rerun:
        results["benchmarks"] = {}
    for bench in benches:
        by_tool = results["benchmarks"].setdefault(bench.stem, {})
        with tempfile.TemporaryDirectory(prefix=f"fatag-compare-{bench.stem}-") as temporary:
            directory = Path(temporary)
            for tool in ("atalanta", "d", "podem", "fan", "sat"):
                if "collapsed" in by_tool.get(tool, {}):
                    continue
                print(f"{bench.stem}: running {tool}", flush=True)
                try:
                    if tool == "atalanta":
                        by_tool[tool] = atalanta_result(
                            atalanta, bench, directory, args.atalanta_timeout)
                    else:
                        by_tool[tool] = fatag_result(
                            fatag, bench, tool, directory, args.time_limit,
                            args.time_limit * 4 + 30)
                    print(f"{bench.stem}: {tool} "
                          f"FC {metric_percent(by_tool[tool]['fc'])} "
                          f"TC {metric_percent(by_tool[tool]['tc'])} "
                          f"AE {metric_percent(by_tool[tool]['ae'])} "
                          f"CPU {by_tool[tool]['cpu_seconds']:.3f}s", flush=True)
                except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as error:
                    by_tool[tool] = {"error": str(error)}
                    print(f"{bench.stem}: {tool} failed: {error}", file=sys.stderr,
                          flush=True)
                render(prefix, results)
    render(prefix, results)
    if any("collapsed" not in data for by_tool in results["benchmarks"].values()
           for data in by_tool.values()):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
