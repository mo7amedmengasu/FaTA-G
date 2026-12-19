"""CircuitGraph oracle for the repository's numeric-name ISCAS BENCH files."""

import re
from pathlib import Path

import circuitgraph as cg


_PORT = re.compile(r"(INPUT|OUTPUT)\s*\(\s*([^\s(),]+)\s*\)", re.IGNORECASE)
_GATE = re.compile(
    r"([^\s=(),]+)\s*=\s*([A-Za-z]+)\s*\(\s*([^()]*)\s*\)", re.IGNORECASE
)


def load_bench(path):
    """Return a CircuitGraph and PI/PO aliases in BENCH declaration order.

    CircuitGraph's BENCH reader requires identifiers to begin with a letter.
    Our benchmark files use numeric net names, so every net gets a stable alias.
    """
    path = Path(path)
    aliases = {}

    def alias(name):
        if name not in aliases:
            aliases[name] = "n" + str(len(aliases))
        return aliases[name]

    lines = []
    inputs = []
    outputs = []
    for number, raw in enumerate(path.read_text().splitlines(), 1):
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        port = _PORT.fullmatch(line)
        if port:
            kind, name = port.groups()
            mapped = alias(name)
            lines.append("{}({})".format(kind.upper(), mapped))
            (inputs if kind.upper() == "INPUT" else outputs).append(mapped)
            continue
        gate = _GATE.fullmatch(line)
        if gate:
            output, kind, arguments = gate.groups()
            names = [name.strip() for name in arguments.split(",")]
            if not all(names):
                raise ValueError("{}:{}: empty gate input".format(path, number))
            lines.append(
                "{} = {}({})".format(
                    alias(output), kind.upper(), ",".join(alias(name) for name in names)
                )
            )
            continue
        raise ValueError("{}:{}: unsupported BENCH line: {}".format(path, number, line))

    circuit = cg.io.bench_to_circuit("\n".join(lines), path.stem)
    if circuit.inputs() != set(inputs) or circuit.outputs() != set(outputs):
        raise ValueError("{}: CircuitGraph did not load the expected ports".format(path))
    return circuit, inputs, outputs


def simulate(circuit, inputs, outputs, vector):
    """Use CircuitGraph's SAT model to evaluate a fully specified input vector."""
    if len(vector) != len(inputs) or set(vector) - {"0", "1"}:
        raise ValueError("invalid binary input vector: {}".format(vector))
    assumptions = {name: bit == "1" for name, bit in zip(inputs, vector)}
    model = cg.sat.solve(circuit, assumptions=assumptions)
    if model is False:
        raise ValueError("input vector unexpectedly made the circuit unsatisfiable")
    return "".join("1" if model[name] else "0" for name in outputs)
