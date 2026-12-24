"""Check a FaTA-G report pair against schema/fatag-report.schema.json.

Three things are verified:

1. The JSON validates against the schema (a dependency-free subset of JSON
   Schema: types, required, enum, additionalProperties, patterns, bounds).
2. Every section 8.2 data line of the text report has the value the schema says
   it should have in the JSON. The mapping lives in the schema itself, as the
   `x-report-key` annotation on each property, so the two cannot drift apart.
3. The section 8.3 consistency rules hold.

Usage: check_report_json.py <fata-g> <netlist.bench> [extra tool arguments...]
"""

import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

SCHEMA = Path(__file__).resolve().parent.parent / "schema" / "fatag-report.schema.json"
# The regex a grader is told to use in section 8.1.
DATA_LINE = re.compile(r"^\s*([A-Za-z0-9 ()/_-]+?)\s*:\s*(.+)$")


class Failure(Exception):
    pass


def check(condition, message):
    if not condition:
        raise Failure(message)


# --- a small JSON Schema subset -------------------------------------------

def validate(node, schema, root, path="$"):
    if "$ref" in schema:
        target = root
        for part in schema["$ref"].lstrip("#/").split("/"):
            target = target[part]
        return validate(node, target, root, path)

    kinds = schema.get("type")
    if kinds is not None:
        kinds = [kinds] if isinstance(kinds, str) else kinds
        ok = False
        for kind in kinds:
            if kind == "object":
                ok |= isinstance(node, dict)
            elif kind == "array":
                ok |= isinstance(node, list)
            elif kind == "string":
                ok |= isinstance(node, str)
            elif kind == "integer":
                ok |= isinstance(node, int) and not isinstance(node, bool)
            elif kind == "number":
                ok |= isinstance(node, (int, float)) and not isinstance(node, bool)
            elif kind == "boolean":
                ok |= isinstance(node, bool)
            elif kind == "null":
                ok |= node is None
        check(ok, f"{path}: expected type {kinds}, got {type(node).__name__}")

    if "enum" in schema:
        check(node in schema["enum"], f"{path}: {node!r} not in {schema['enum']}")
    if isinstance(node, str) and "pattern" in schema:
        check(re.search(schema["pattern"], node),
              f"{path}: {node!r} does not match {schema['pattern']}")
    if isinstance(node, (int, float)) and not isinstance(node, bool):
        if "minimum" in schema:
            check(node >= schema["minimum"], f"{path}: {node} below minimum")

    if isinstance(node, dict):
        for name in schema.get("required", []):
            check(name in node, f"{path}: missing required property {name!r}")
        properties = schema.get("properties", {})
        extra = schema.get("additionalProperties", True)
        names = schema.get("propertyNames")
        for key, value in node.items():
            if names and "pattern" in names:
                check(re.search(names["pattern"], key),
                      f"{path}: property name {key!r} does not match {names['pattern']}")
            if key in properties:
                validate(value, properties[key], root, f"{path}.{key}")
            elif isinstance(extra, dict):
                validate(value, extra, root, f"{path}.{key}")
            else:
                for pattern, sub in schema.get("patternProperties", {}).items():
                    if re.search(pattern, key):
                        validate(value, sub, root, f"{path}.{key}")
                        break
                else:
                    check(extra is not False, f"{path}: unexpected property {key!r}")

    if isinstance(node, list) and "items" in schema:
        for index, item in enumerate(node):
            validate(item, schema["items"], root, f"{path}[{index}]")


# --- text/JSON agreement ---------------------------------------------------

def percent(text):
    return None if text.strip() == "N/A" else float(text.strip().rstrip("%"))


def labelled(text):
    out = {}
    for token in text.split():
        label, _, value = token.rpartition(":")
        out[label] = value
    return out


def compare(kind, key, text_value, json_value):
    if kind == "ignore":
        return
    if kind == "string":
        check(text_value.strip() == json_value,
              f"{key}: text {text_value.strip()!r} != json {json_value!r}")
    elif kind == "integer":
        check(int(text_value) == json_value,
              f"{key}: text {text_value.strip()} != json {json_value}")
    elif kind == "number":
        check(abs(float(text_value) - json_value) < 1e-9,
              f"{key}: text {text_value.strip()} != json {json_value}")
    elif kind == "percent":
        expected = percent(text_value)
        if expected is None or json_value is None:
            check(expected is None and json_value is None,
                  f"{key}: text {text_value.strip()} != json {json_value}")
        else:
            check(abs(expected - json_value) < 5e-3,
                  f"{key}: text {expected} != json {json_value}")
    elif kind == "labelled_counts":
        pairs = labelled(text_value)
        check({k: int(v) for k, v in pairs.items()} == json_value,
              f"{key}: text {pairs} != json {json_value}")
    elif kind == "labelled_percents":
        pairs = labelled(text_value)
        check(set(pairs) == set(json_value),
              f"{key}: labels differ, text {sorted(pairs)} vs json {sorted(json_value)}")
        for label, value in pairs.items():
            expected, actual = percent(value), json_value[label]["percent"]
            if expected is None or actual is None:
                check(expected is None and actual is None, f"{key}/{label}: N/A mismatch")
            else:
                check(abs(expected - actual) < 5e-3,
                      f"{key}/{label}: text {expected} != json {actual}")
    else:
        raise Failure(f"{key}: unknown comparison kind {kind!r}")


def mapped_properties(schema, root):
    """Yields (text key, comparison kind, json path) for every annotated field."""
    for section, sub in schema["properties"].items():
        for name, spec in sub.get("properties", {}).items():
            if "x-report-key" in spec:
                yield spec["x-report-key"], spec.get("x-compare", "string"), (section, name)


def main():
    executable, bench = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
    schema = json.loads(SCHEMA.read_text())

    with tempfile.TemporaryDirectory(prefix="fatag-schema-") as directory:
        text_path = Path(directory) / "r.txt"
        json_path = Path(directory) / "r.json"
        subprocess.run([str(executable), str(bench), "--out", str(text_path),
                        "--json", str(json_path)] + sys.argv[3:],
                       stdout=subprocess.DEVNULL, check=True)
        text = text_path.read_text()
        report = json.loads(json_path.read_text())

    validate(report, schema, schema)

    lines = {}
    for line in text.splitlines():
        # Detection-table and vector rows are checked separately. Match them
        # precisely: "  Faults detected : 22" also begins with two spaces and F.
        if re.match(r"^\s+F\d{3,}\s*\|", line) or re.match(r"^\s+v\d{3,}\s", line):
            continue
        match = DATA_LINE.match(line)
        if match and not match.group(1).startswith("APPENDIX"):
            lines.setdefault(match.group(1), match.group(2))

    seen = 0
    for key, kind, (section, name) in mapped_properties(schema, schema):
        check(key in lines, f"text report has no line for {key!r}")
        compare(kind, key, lines[key], report[section][name])
        seen += 1
    check(seen >= 30, f"only {seen} mapped fields were checked")

    unmapped = set(lines) - {k for k, _, _ in mapped_properties(schema, schema)}
    check(not unmapped, f"text report has lines with no schema counterpart: {sorted(unmapped)}")

    circuit, faults, atpg, coverage = (report["circuit"], report["faults"],
                                       report["atpg"], report["coverage"])
    evaluated = faults["collapsed"]
    check(atpg["detected"] + atpg["undetectable"] + atpg["aborted"] == evaluated,
          "8.3/1: D + U + A != size of evaluated list")
    check(faults["uncollapsed_sa0"] + faults["uncollapsed_sa1"] == faults["uncollapsed"],
          "8.3/2: uncollapsed SA0 + SA1 != total")
    check(faults["collapsed_sa0"] + faults["collapsed_sa1"] == evaluated,
          "8.3/2: collapsed SA0 + SA1 != total")
    check(faults["uncollapsed"] == 2 * circuit["lines"],
          "8.3/2: uncollapsed faults != 2 x lines")
    check(sum(circuit["gate_types"].values()) == circuit["gates"],
          "8.3/3: gate-type counts do not sum to Gates")
    check(circuit["nets"] == circuit["primary_inputs"] + circuit["gates"],
          "8.3/3: nets != PIs + gates")
    for name, value, (num, den) in (
            ("fc", coverage["fc"], (atpg["detected"], evaluated)),
            ("tc", coverage["tc"], (atpg["detected"], evaluated - atpg["undetectable"])),
            ("ae", coverage["ae"], (atpg["detected"] + atpg["undetectable"], evaluated))):
        expected = None if den == 0 else round(100.0 * num / den, 2)
        if expected is None:
            check(value is None, f"8.3/4: {name} should be null")
        else:
            check(value is not None and abs(value - expected) < 5e-3,
                  f"8.3/4: {name} {value} does not recompute to {expected}")
    for group in ("by_driver_type", "by_level"):
        total = sum(b["total"] for b in coverage[group].values())
        detected = sum(b["detected"] for b in coverage[group].values())
        check(total == evaluated, f"8.3/5: {group} totals {total} != evaluated {evaluated}")
        check(detected == atpg["detected"],
              f"8.3/5: {group} detected {detected} != {atpg['detected']}")
    check(len(report["vectors"]) == atpg["patterns_after_compaction"],
          "8.3/6: vector count != patterns after compaction")
    for vector in report["vectors"]:
        check(len(vector["bits"]) == circuit["primary_inputs"],
              f"8.3/6: vector {vector['id']} is not {circuit['primary_inputs']} bits")
    identifiers = {v["id"] for v in report["vectors"]}
    for row in report["detection_table"]:
        if row["status"] == "Detected":
            check(row["detecting_vectors"], f"8.3/7: {row['fault_id']} names no vector")
            check(set(row["detecting_vectors"]) <= identifiers,
                  f"8.3/7: {row['fault_id']} names a vector not in the appendix")
    check(len(report["detection_table"]) == evaluated,
          "detection table does not have one row per evaluated fault")

    print(f"{bench.name}: JSON matches the schema, agrees with all {seen} section 8.2 "
          f"report lines, and satisfies the section 8.3 consistency rules")


if __name__ == "__main__":
    try:
        main()
    except Failure as error:
        print(f"FAIL: {error}", file=sys.stderr)
        sys.exit(1)
