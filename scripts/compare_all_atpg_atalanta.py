"""Compare FaTA-G against Atalanta on every BENCH file in a directory.

Two comparisons are run over the same benchmarks on the same machine:

A. Structural search only. FaTA-G's PODEM and FAN with the SAT fallback
   disabled, against Atalanta with its second FAN phase disabled (-B 0). This
   measures the structural searches against each other with nothing behind
   them, so a fault abandoned on the backtrack limit stays aborted in both.

B. Best against best. FaTA-G's PODEM and FAN with the SAT fallback enabled,
   against Atalanta with its second FAN phase and static learning enabled
   (-B 1000 -L). This measures each tool as its author would actually run it.

Both comparisons fix the remaining knobs so the two tools agree where they can:
a 1000-backtrack limit, seed 1, zero X-fill, no test-pattern compaction in
Atalanta, and no random-pattern phase. Every configuration is run five times
and the reported CPU time is the median from the external timer, which measures
whole-process user + system time for both tools identically.

Writes resumable JSON plus Markdown and CSV summaries using the specification's
fault coverage (FC), test coverage (TC), and ATPG effectiveness (AE).
"""

import argparse
import csv
import io
import json
import re
import resource
import statistics
import subprocess
import sys
import tempfile
from decimal import Decimal, ROUND_HALF_UP
from pathlib import Path

REPEATS = 5

# Each comparison names the FaTA-G configurations it runs and the single
# Atalanta configuration they are measured against. Labels carry the whole
# configuration, because "FAN" alone does not say whether the SAT fallback was
# behind it, and the two sets of numbers are not comparable.
MODES = {
    "structural": {
        "title": "A. Structural search only",
        "summary": "FaTA-G with the SAT fallback off, against Atalanta with its "
                   "second FAN phase off (-B 0). Neither tool has a complete "
                   "procedure behind its structural search, so faults abandoned "
                   "on the backtrack limit are reported as aborted by both.",
        "fatag": [
            {"key": "podem", "algorithm": "podem", "sat_fallback": "off",
             "label": "PODEM, no SAT fallback"},
            {"key": "fan", "algorithm": "fan", "sat_fallback": "off",
             "label": "FAN, no SAT fallback"},
        ],
        "atalanta": {"label": "Atalanta -b 1000 -B 0",
                     "args": ["-b", "1000", "-B", "0"]},
    },
    "best": {
        "title": "B. Best against best",
        "summary": "FaTA-G with the SAT fallback on, against Atalanta with its "
                   "second FAN phase and static learning on (-B 1000 -L). Each "
                   "tool is run as it is meant to be used, so this compares "
                   "complete configurations rather than one search against another.",
        "fatag": [
            {"key": "podem", "algorithm": "podem", "sat_fallback": "on",
             "label": "PODEM + SAT"},
            {"key": "fan", "algorithm": "fan", "sat_fallback": "on",
             "label": "FAN + SAT"},
        ],
        "atalanta": {"label": "Atalanta -b 1000 -B 1000 -L",
                     "args": ["-b", "1000", "-B", "1000", "-L"]},
    },
}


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


def atalanta_command(executable, bench, directory, extra):
    # -r 0 disables the random-pattern phase, -N disables test compaction and
    # -s 1 fixes the seed; -b, -B and -L are what the two comparisons vary.
    return [str(executable), "-r", "0", "-N", "-s", "1", *extra,
            "-t", str(directory / "atalanta.test"), str(bench)]


def atalanta_result(executable, bench, directory, timeout, extra):
    command = atalanta_command(executable, bench, directory, extra)
    output, process_cpu = run(command, timeout)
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
                cpu_seconds=float(total.group(1)), process_cpu_seconds=process_cpu,
                command=command)


def fatag_command(executable, bench, setup, directory, time_limit):
    stem = f"{setup['algorithm']}-{setup['sat_fallback']}"
    return [str(executable), str(bench),
            "--algorithm", setup["algorithm"],
            "--sat-fallback", setup["sat_fallback"],
            "--fill", "zero",
            "--seed", "1",
            "--backtrack-limit", "1000",
            "--time-limit", str(time_limit),
            "--out", str(directory / f"{stem}.txt"),
            "--json", str(directory / f"{stem}.json")]


def fatag_result(executable, bench, setup, directory, time_limit, timeout):
    command = fatag_command(executable, bench, setup, directory, time_limit)
    _, process_cpu = run(command, timeout)
    data = json.loads(Path(command[command.index("--json") + 1]).read_text())
    atpg = data["atpg"]
    collapsed = data["faults"]["collapsed"]
    detected = atpg["detected"]
    redundant = atpg["undetectable"]
    aborted = atpg["aborted"]
    return dict(collapsed=collapsed, detected=detected, redundant=redundant,
                aborted=aborted, **coverage(detected, redundant, aborted, collapsed),
                cpu_seconds=atpg["cpu_seconds"], process_cpu_seconds=process_cpu,
                command=command)


def repeated(measure, repeats):
    """Run a measurement `repeats` times and keep the median CPU time.

    Fault counts must not move between runs: both tools are deterministic under
    these settings, so if they do, the timings are not comparable and the entry
    is flagged rather than quietly averaged.
    """
    samples = [measure() for _ in range(repeats)]
    signatures = {tuple(sample[key] for key in
                        ("collapsed", "detected", "redundant", "aborted"))
                  for sample in samples}
    result = dict(samples[0])
    process = sorted(sample["process_cpu_seconds"] for sample in samples)
    internal = sorted(sample["cpu_seconds"] for sample in samples)
    result["process_cpu_seconds"] = statistics.median(process)
    result["cpu_seconds"] = statistics.median(internal)
    result["runs"] = repeats
    result["process_cpu_seconds_min"] = process[0]
    result["process_cpu_seconds_max"] = process[-1]
    if len(signatures) != 1:
        result["unstable_counts"] = sorted(signatures)
    return result


def save(path, contents):
    temp = path.with_name(path.name + ".tmp")
    temp.write_text(contents)
    temp.replace(path)


def csv_rows(results):
    rows = []
    for mode, by_bench in results["comparisons"].items():
        for name, by_tool in by_bench.items():
            reference = by_tool.get("atalanta", {})
            for setup in MODES[mode]["fatag"]:
                own = by_tool.get(setup["key"], {})
                row = {"comparison": mode, "benchmark": name,
                       "fatag_configuration": setup["label"],
                       "atalanta_configuration": MODES[mode]["atalanta"]["label"]}
                for title, data in (("fatag", own), ("atalanta", reference)):
                    for key in ("collapsed", "detected", "redundant", "aborted",
                                "fc", "tc", "ae", "cpu_seconds",
                                "process_cpu_seconds", "process_cpu_seconds_min",
                                "process_cpu_seconds_max"):
                        value = data.get(key, "")
                        row[f"{title}_{key}"] = metric_text(value) if key in (
                            "fc", "tc", "ae") and value != "" else value
                    row[f"{title}_command"] = " ".join(data.get("command", []))
                    row[f"{title}_error"] = data.get("error", "")
                rows.append(row)
    return rows


def table(results, mode, setup):
    own_label = setup["label"]
    reference_label = MODES[mode]["atalanta"]["label"]
    lines = [f"### {own_label} versus {reference_label}", "",
             f"| Benchmark | Faults FaTA-G/Atalanta "
             f"| {own_label} D/U/A | {reference_label} D/U/A "
             f"| {own_label} FC | {reference_label} FC "
             f"| {own_label} TC | {reference_label} TC "
             f"| {own_label} AE | {reference_label} AE "
             f"| {own_label} CPU s | {reference_label} CPU s |",
             "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|"]

    def value(data, key, digits=2):
        if key not in data:
            return "error" if "error" in data else "pending"
        if key in ("fc", "tc", "ae"):
            return metric_percent(data[key])
        return f"{data[key]:.{digits}f}"

    def counts(data):
        if "collapsed" not in data:
            return "error" if "error" in data else "pending"
        return "/".join(str(data[key]) for key in
                        ("detected", "redundant", "aborted"))

    for name, by_tool in results["comparisons"][mode].items():
        own = by_tool.get(setup["key"], {})
        reference = by_tool.get("atalanta", {})
        faults = f"{own.get('collapsed', '—')}/{reference.get('collapsed', '—')}"
        lines.append("| {} | {} | {} | {} | {} | {} | {} | {} | {} | {} | {} | {} |".format(
            name, faults, counts(own), counts(reference),
            value(own, "fc"), value(reference, "fc"),
            value(own, "tc"), value(reference, "tc"),
            value(own, "ae"), value(reference, "ae"),
            value(own, "process_cpu_seconds", 3),
            value(reference, "process_cpu_seconds", 3)))
    lines.append("")
    return lines


def render(prefix, results):
    for by_bench in results["comparisons"].values():
        for by_tool in by_bench.values():
            for data in by_tool.values():
                if "collapsed" in data:
                    data.update(coverage(data["detected"], data["redundant"],
                                         data["aborted"], data["collapsed"]))
    save(prefix.with_suffix(".json"), json.dumps(results, indent=2) + "\n")

    rows = csv_rows(results)
    if rows:
        output = io.StringIO()
        writer = csv.DictWriter(output, fieldnames=rows[0].keys(),
                                lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)
        save(prefix.with_suffix(".csv"), output.getvalue())

    configuration = results["configuration"]
    lines = ["# FaTA-G versus Atalanta: two configurations", "",
             "D = detected, U = proven undetectable, A = aborted, T = D + U + A. "
             "FC = D / T; TC = D / (T - U); AE = (D + U) / T. All percentages use "
             "two decimal half-up rounding; a zero denominator is N/A.", "",
             "Column headings name the whole configuration. A FaTA-G column "
             "labelled \"FAN\" alone would be misleading: the same search reports "
             "very different undetectable and aborted counts depending on whether "
             "the SAT fallback is behind it, and the same holds for Atalanta with "
             "and without its second FAN phase.", "",
             f"Both tools are fixed to a 1000-backtrack limit, seed 1 and zero "
             f"X-fill, with Atalanta's random-pattern phase (-r 0) and test-pattern "
             f"compaction (-N) disabled. FaTA-G is given a "
             f"{configuration['time_limit_seconds']:g}-second ATPG CPU budget per "
             f"run; final simulation, compaction and reporting can take additional "
             f"time. Every configuration was run {configuration['repeats']} times on "
             f"the same machine from the same release build. CPU columns are the "
             f"median whole-process user + system CPU time from one external timer "
             f"applied identically to both tools; the CSV also carries the minimum, "
             f"the maximum and each tool's internally reported CPU time.", "",
             "Full command lines for every measurement are recorded in the JSON "
             "companion, under each benchmark's tool entry.", ""]

    for mode, definition in MODES.items():
        if mode not in results["comparisons"]:
            continue
        lines += [f"## {definition['title']}", "", definition["summary"], ""]
        first = next(iter(results["comparisons"][mode].values()), {})
        for key, label in [(setup["key"], setup["label"])
                           for setup in definition["fatag"]] + \
                          [("atalanta", definition["atalanta"]["label"])]:
            command = first.get(key, {}).get("command")
            if command:
                lines += [f"{label}:", "", "```", " ".join(command), "```", ""]
        for setup in definition["fatag"]:
            lines += table(results, mode, setup)

    unstable = [(mode, name, tool)
                for mode, by_bench in results["comparisons"].items()
                for name, by_tool in by_bench.items()
                for tool, data in by_tool.items() if "unstable_counts" in data]
    if unstable:
        lines += ["## Unstable measurements", "",
                  "Fault counts moved between repeats, so the medians are not "
                  "comparable for these entries:", ""]
        lines += [f"- {mode} {name} {tool}" for mode, name, tool in unstable]
        lines.append("")

    mismatches = sorted({f"{mode} {name}"
                         for mode, by_bench in results["comparisons"].items()
                         for name, by_tool in by_bench.items()
                         if len({data["collapsed"] for data in by_tool.values()
                                 if "collapsed" in data}) > 1})
    if mismatches:
        lines += ["Collapsed fault counts differ on: " + ", ".join(mismatches) +
                  ". Coverage percentages use each tool's own fault list.", ""]

    errors = [(mode, name, tool, data["error"])
              for mode, by_bench in results["comparisons"].items()
              for name, by_tool in by_bench.items()
              for tool, data in by_tool.items() if "error" in data]
    if errors:
        lines += ["## Run errors", ""]
        lines += [f"- {mode} {name} {tool}: {error}"
                  for mode, name, tool, error in errors]
        lines.append("")
    save(prefix.with_suffix(".md"), "\n".join(lines))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fatag", type=Path)
    parser.add_argument("atalanta", type=Path)
    parser.add_argument("benchmarks", type=Path)
    parser.add_argument("--output", type=Path,
                        default=Path("reports/atpg_atalanta_two_configurations"))
    parser.add_argument("--time-limit", type=float, default=60)
    parser.add_argument("--atalanta-timeout", type=float, default=1800)
    parser.add_argument("--repeats", type=int, default=REPEATS)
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
                "backtrack_limit": 1000, "seed": 1, "fill": "zero",
                "repeats": args.repeats,
                "comparisons": {mode: {
                    "fatag": [setup["label"] for setup in definition["fatag"]],
                    "atalanta": definition["atalanta"]["label"]}
                    for mode, definition in MODES.items()}}

    summary = prefix.with_suffix(".json")
    if summary.exists():
        results = json.loads(summary.read_text())
        if results.get("configuration") != metadata:
            parser.error("existing comparison has different settings; choose another --output")
    else:
        # Never write beside Markdown or CSV this script did not produce.
        for suffix in (".md", ".csv"):
            if prefix.with_suffix(suffix).exists():
                parser.error(f"{prefix.with_suffix(suffix)} already exists; "
                             "choose another --output")
        results = {"configuration": metadata, "comparisons": {}}
    if args.rerun:
        results["comparisons"] = {}

    failures = False
    for mode, definition in MODES.items():
        by_bench = results["comparisons"].setdefault(mode, {})
        for bench in benches:
            by_tool = by_bench.setdefault(bench.stem, {})
            jobs = [(setup["key"], setup) for setup in definition["fatag"]]
            jobs.append(("atalanta", definition["atalanta"]))
            with tempfile.TemporaryDirectory(
                    prefix=f"fatag-compare-{mode}-{bench.stem}-") as temporary:
                directory = Path(temporary)
                for key, setup in jobs:
                    if "collapsed" in by_tool.get(key, {}):
                        continue
                    print(f"{mode} {bench.stem}: {setup['label']} "
                          f"({args.repeats} runs)", flush=True)
                    try:
                        if key == "atalanta":
                            def measure(setup=setup):
                                return atalanta_result(atalanta, bench, directory,
                                                       args.atalanta_timeout,
                                                       setup["args"])
                        else:
                            def measure(setup=setup):
                                return fatag_result(fatag, bench, setup, directory,
                                                    args.time_limit,
                                                    args.time_limit * 4 + 30)
                        by_tool[key] = repeated(measure, args.repeats)
                        print(f"{mode} {bench.stem}: {setup['label']} "
                              f"FC {metric_percent(by_tool[key]['fc'])} "
                              f"TC {metric_percent(by_tool[key]['tc'])} "
                              f"AE {metric_percent(by_tool[key]['ae'])} "
                              f"median CPU {by_tool[key]['process_cpu_seconds']:.3f}s",
                              flush=True)
                    except (OSError, ValueError, RuntimeError,
                            subprocess.TimeoutExpired) as error:
                        by_tool[key] = {"error": str(error)}
                        failures = True
                        print(f"{mode} {bench.stem}: {setup['label']} failed: {error}",
                              file=sys.stderr, flush=True)
                    render(prefix, results)
    render(prefix, results)
    if failures:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
