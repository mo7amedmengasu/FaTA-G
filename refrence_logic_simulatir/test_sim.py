"""Generate CircuitGraph expectations and run the C++ simulator comparison."""

import random
import subprocess
import sys
import tempfile
from pathlib import Path

try:
    from simulator import load_bench, simulate
except ImportError as error:
    raise SystemExit(
        "CircuitGraph reference needs circuitgraph and python-sat: {}".format(error)
    )


def vectors(width):
    if width == 5:
        return [format(value, "05b") for value in range(32)]

    samples = ["0" * width, "1" * width]
    samples.append("".join("01"[index % 2] for index in range(width)))
    samples.append("".join("10"[index % 2] for index in range(width)))
    rng = random.Random(0xF17A + width)
    while len(samples) < 8:
        vector = "".join(str(rng.randrange(2)) for _ in range(width))
        if vector not in samples:
            samples.append(vector)
    return samples


def main():
    if len(sys.argv) < 3:
        raise SystemExit("usage: test_sim.py <cpp-test-executable> <benchmark.bench> ...")

    executable = sys.argv[1]
    benchmarks = sys.argv[2:]
    with tempfile.TemporaryDirectory(prefix="fatag-logic-") as directory:
        oracle = Path(directory) / "expected.tsv"
        with oracle.open("w") as output:
            for path in benchmarks:
                circuit, inputs, outputs = load_bench(path)
                patterns = vectors(len(inputs))
                output.write("{}\t{}\n".format(path, len(patterns)))
                for pattern in patterns:
                    output.write("{}\t{}\n".format(
                        pattern, simulate(circuit, inputs, outputs, pattern)
                    ))
        return subprocess.call([executable, str(oracle)] + benchmarks)


if __name__ == "__main__":
    sys.exit(main())
