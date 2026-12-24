"""Compare D-search telemetry with vectors independently produced by Atalanta."""
import argparse
import json
import re
from functools import lru_cache
from pathlib import Path


def bench_circuit(path):
    inputs, outputs, gates = [], [], {}
    for raw in path.read_text().splitlines():
        line = raw.partition("#")[0].strip()
        if not line:
            continue
        declaration = re.fullmatch(r"(INPUT|OUTPUT)\s*\(\s*([^\s(),]+)\s*\)", line, re.I)
        if declaration:
            (inputs if declaration.group(1).upper() == "INPUT" else outputs).append(
                declaration.group(2))
            continue
        gate = re.fullmatch(r"([^\s=]+)\s*=\s*(\w+)\s*\(([^)]*)\)", line)
        if not gate:
            raise ValueError("unrecognized BENCH line: " + line)
        gates[gate.group(1)] = (gate.group(2).upper(),
                               [name.strip() for name in gate.group(3).split(",")])
    return inputs, outputs, gates


def gate_value(kind, values):
    if kind == "AND": return int(all(values))
    if kind == "NAND": return int(not all(values))
    if kind == "OR": return int(any(values))
    if kind == "NOR": return int(not any(values))
    if kind == "XOR": return sum(values) % 2
    if kind == "XNOR": return 1 - sum(values) % 2
    if kind == "NOT": return 1 - values[0]
    if kind in ("BUFF", "BUF"): return values[0]
    raise ValueError("unknown gate " + kind)


def witness(circuit, fault, bits):
    inputs, outputs, gates = circuit
    branch = re.fullmatch(r"(.+)->(.+)\[(\d+)\]", fault["line"])
    if not branch:
        raise ValueError("this diagnostic expects a gate-input branch fault")
    source, sink, pin = branch.group(1), branch.group(2), int(branch.group(3))
    stuck = int(fault["type"][-1])
    pi = dict(zip(inputs, map(int, bits)))

    @lru_cache(None)
    def value(net, faulty):
        if net in pi:
            return pi[net]
        kind, names = gates[net]
        values = [value(name, faulty) for name in names]
        if faulty and net == sink:
            values[pin] = stuck
        return gate_value(kind, values)

    sink_kind, sink_inputs = gates[sink]
    good_inputs = [value(name, False) for name in sink_inputs]
    faulty_inputs = [value(name, True) for name in sink_inputs]
    faulty_inputs[pin] = stuck
    before = value(source, False)
    other = [(name, value(name, False)) for index, name in enumerate(sink_inputs)
             if index != pin]
    good, bad = value(sink, False), value(sink, True)
    changed = [name for name in outputs if value(name, False) != value(name, True)]
    return before, sink_kind, other, good, bad, changed, good_inputs, faulty_inputs


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bench", type=Path)
    parser.add_argument("baseline_json", type=Path)
    parser.add_argument("final_json", type=Path)
    parser.add_argument("atalanta_vectors_json", type=Path)
    parser.add_argument("no_drop_json", type=Path,
                        help="D report with --no-drop, retaining each direct search trace")
    parser.add_argument("fault_ids", nargs="+", help="FaTA-G F### identifiers")
    args = parser.parse_args()
    circuit = bench_circuit(args.bench)
    baseline = json.loads(args.baseline_json.read_text())
    final = json.loads(args.final_json.read_text())
    reference = json.loads(args.atalanta_vectors_json.read_text())
    direct = json.loads(args.no_drop_json.read_text())
    before = {row["fault_id"]: row for row in baseline["detection_table"]}
    after = {row["fault_id"]: row for row in final["detection_table"]}
    cross = {row["fault_id"]: row for row in reference["detection_table"]}
    direct_rows = {row["fault_id"]: row for row in direct["detection_table"]}
    vectors = {item["id"]: item["bits"] for item in reference["vectors"]}
    print("# c432 D-frontier diagnosis\n")
    print("Atalanta vectors are used only as an independent witness and are not fed to ATPG.\n")
    print("| Fault | Baseline | Final | Atalanta witness |")
    print("|---|---|---|---|")
    for fid in args.fault_ids:
        old = before[fid]
        new = after[fid]
        search = old["search"]
        witnesses = cross[fid]["detecting_vectors"]
        witness_id = witnesses[0] if witnesses else "none"
        print("| {} {} {} | {} after {} backtracks | {} | {} |".format(
            fid, old["line"], old["type"], search["termination_reason"],
            search["backtracks"], new["status"], witness_id))
    for fid in args.fault_ids:
        old = before[fid]
        search = old["search"]
        print("\n## {}: {} {}\n".format(fid, old["line"], old["type"]))
        counts = sorted(search["frontier_choice_counts"],
                        key=lambda row: (-row["choices"], row["frontier"], row["gate"]))
        print("Baseline choices: {} D-frontier, {} J-frontier. Most selected gates: {}.\n".format(
            sum(row["choices"] for row in counts if row["frontier"] == "D"),
            sum(row["choices"] for row in counts if row["frontier"] == "J"),
            ", ".join("{}:{} ({})".format(row["frontier"], row["gate"], row["choices"])
                      for row in counts[:5])))
        witnesses = cross[fid]["detecting_vectors"]
        if not witnesses:
            print("Atalanta's supplied vectors have no witness for this fault.\n")
            continue
        vector_id = witnesses[0]
        bits = vectors[vector_id]
        source, kind, other, good, bad, outputs, good_inputs, faulty_inputs = witness(
            circuit, old, bits)
        print("Atalanta {} = `{}`. At the branch source the good value is {} and the fault forces {}."
              .format(vector_id, bits, source, old["type"][-1]))
        print("The {} sink's other inputs are {}; its output is {} in the good circuit and {} "
              "in the faulty circuit. Differing primary outputs: {}.\n".format(
                  kind, ", ".join("{}={}".format(name, value) for name, value in other),
                  good, bad, ", ".join(outputs)))
        sink = re.fullmatch(r"(.+)->(.+)\[(\d+)\]", old["line"]).group(2)
        choices = [choice for choice in direct_rows[fid]["search"]["frontier_trace"]
                   if choice["frontier"] == "D" and choice["gate"] == sink]
        witness_good = "".join(map(str, good_inputs))
        witness_faulty = "".join(map(str, faulty_inputs))
        print("Atalanta's complete sink input values are good `{}` and faulty `{}`."
              .format(witness_good, witness_faulty))
        for choice in choices:
            match = all(assigned == "X" or assigned == actual
                        for assigned, actual in zip(choice["good_cover"], witness_good)) and all(
                            assigned == "X" or assigned == actual
                            for assigned, actual in zip(choice["faulty_cover"], witness_faulty))
            print("The final D search chose sink covers good `{}` and faulty `{}`; they are {} "
                  "with that Atalanta witness.\n".format(
                      choice["good_cover"], choice["faulty_cover"],
                      "compatible" if match else "different from"))
    print("\nThe historical baseline recorded all selected-gate counts and only the last 32 "
          "individual covers. Its backtrack count can exceed 1000 slightly because of an unwind "
          "accounting bug corrected in the final implementation.\n")


if __name__ == "__main__":
    main()
