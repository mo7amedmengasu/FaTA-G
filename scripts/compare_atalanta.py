"""Compare FaTA-G equivalence fault counts with the local Atalanta executable."""

import re
import subprocess
import sys
import tempfile
from pathlib import Path


FATAG_COUNT = re.compile(
    r"^([^:\n]+): original (\d+), equivalence (\d+), dominance (\d+), both (\d+)$",
    re.MULTILINE,
)
ATALANTA_COUNT = re.compile(r"Number of collapsed faults\s*:\s*(\d+)")
ATALANTA_NAME = re.compile(r"Name of the circuit\s*:\s*(\S+)")


def run(command, directory, timeout):
    try:
        result = subprocess.run(
            command, cwd=directory, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, timeout=timeout,
        )
    except subprocess.TimeoutExpired as error:
        raise RuntimeError("timed out: {}".format(command[0])) from error
    output = result.stdout.decode(errors="replace")
    if result.returncode != 0:
        raise RuntimeError(
            "{} exited with code {}:\n{}".format(command[0], result.returncode, output[-2000:])
        )
    return output


def main():
    if len(sys.argv) < 4:
        raise RuntimeError(
            "usage: compare_atalanta.py <atalanta> <test_fault_collapser> <bench> ..."
        )
    atalanta, collapser = sys.argv[1:3]
    benches = [Path(path).resolve() for path in sys.argv[3:]]
    if len(set(path.stem for path in benches)) != len(benches):
        raise RuntimeError("benchmark names must be unique")

    with tempfile.TemporaryDirectory(prefix="fatag-atalanta-") as directory:
        fata_output = run([collapser] + [str(path) for path in benches], directory, 120)
        fata_counts = {}
        for match in FATAG_COUNT.finditer(fata_output):
            name = match.group(1)
            if name in fata_counts:
                raise RuntimeError("duplicate FaTA-G result for " + name)
            fata_counts[name] = int(match.group(3))
        if set(fata_counts) != set(path.stem for path in benches):
            raise RuntimeError("FaTA-G did not report every requested benchmark:\n" + fata_output)

        mismatches = []
        print("Benchmark  FaTA-G equiv  Atalanta  Result", flush=True)
        for bench in benches:
            test_file = str(Path(directory) / (bench.stem + ".test"))
            output = run(
                [atalanta, "-r", "0", "-N", "-b", "1", "-s", "1",
                 "-t", test_file, str(bench)],
                directory, 120,
            )
            count = ATALANTA_COUNT.search(output)
            name = ATALANTA_NAME.search(output)
            if not count or not name or name.group(1) != bench.stem:
                raise RuntimeError("incomplete Atalanta result for {}:\n{}".format(
                    bench, output[-2000:]
                ))
            actual = fata_counts[bench.stem]
            expected = int(count.group(1))
            equal = actual == expected
            print("{:<10} {:>12} {:>9}  {}".format(
                bench.stem, actual, expected, "MATCH" if equal else "MISMATCH"
            ), flush=True)
            if not equal:
                mismatches.append(bench.stem)

    if mismatches:
        raise RuntimeError("equivalence counts differ: " + ", ".join(mismatches))
    print("All {} benchmark equivalence counts match Atalanta.".format(len(benches)))


if __name__ == "__main__":
    try:
        main()
    except RuntimeError as error:
        print("ERROR: {}".format(error), file=sys.stderr)
        sys.exit(1)
