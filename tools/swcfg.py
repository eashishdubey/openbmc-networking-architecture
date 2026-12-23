#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Offline helper for switch configuration documents.

    swcfg.py validate <doc.json> [--platform p.json]
        JSON Schema check (structure only).
    swcfg.py diff <running.json> <candidate.json>
        Object-level diff in the same paths the validator and audit log use
        ("ports/cage1/1", "vlans/100", "lags/po1").
    swcfg.py check-examples <source-root> [--sim path/to/switchd-sim]
        CI gate. Every examples/*.json must pass its schema, and every
        test/data/invalid/*.json must FAIL the schema. With --sim, the invalid
        ones must also be rejected by the real parser and validator, so the
        schema and the C++ cannot drift apart silently.
"""
import argparse
import json
import pathlib
import subprocess
import sys

try:
    import jsonschema
except ImportError:  # pragma: no cover
    sys.exit("swcfg.py needs python3-jsonschema (pip install jsonschema)")


def load(path):
    return json.loads(pathlib.Path(path).read_text())


def schema_errors(doc, schema):
    v = jsonschema.Draft202012Validator(schema)
    return sorted(v.iter_errors(doc), key=lambda e: list(e.absolute_path))


def schema_for(root, doc_path):
    name = "platform" if "platform" in pathlib.Path(doc_path).name else "switch-config"
    return load(root / "schemas" / f"{name}.schema.json")


def objects(doc):
    out = {}
    for section in ("ports", "vlans", "lags", "breakout"):
        for key, val in doc.get(section, {}).items():
            out[f"{section}/{key}"] = val
    if "stp" in doc:
        out["stp"] = doc["stp"]
    return out


def cmd_validate(args):
    root = pathlib.Path(__file__).resolve().parent.parent
    doc = load(args.doc)
    errs = schema_errors(doc, schema_for(root, args.doc))
    for e in errs:
        print(f"ERROR /{'/'.join(map(str, e.absolute_path))}: {e.message}")
    return 1 if errs else 0


def cmd_diff(args):
    a, b = objects(load(args.running)), objects(load(args.candidate))
    for key in sorted(set(a) | set(b)):
        if key not in b:
            print(f"- {key}")
        elif key not in a:
            print(f"+ {key}")
        elif a[key] != b[key]:
            print(f"~ {key}")
    return 0


def cmd_check_examples(args):
    root = pathlib.Path(args.root)
    failures = 0
    for path in sorted((root / "examples").glob("*.json")):
        if path.name.startswith(("backend-", "cages")):
            continue  # daemon wiring files, not configuration documents
        errs = schema_errors(load(path), schema_for(root, path))
        status = "ok" if not errs else f"{len(errs)} schema errors"
        print(f"{'PASS' if not errs else 'FAIL'} {path.relative_to(root)}: {status}")
        for e in errs:
            print(f"     /{'/'.join(map(str, e.absolute_path))}: {e.message}")
        failures += bool(errs)

    cfg_schema = load(root / "schemas/switch-config.schema.json")
    for path in sorted((root / "test/data/invalid").glob("*.json")):
        rejected_by_schema = bool(schema_errors(load(path), cfg_schema))
        line = f"{path.relative_to(root)}: schema {'rejects' if rejected_by_schema else 'ACCEPTS'}"
        ok = rejected_by_schema
        if args.sim:
            r = subprocess.run(
                [args.sim, "validate", str(root / "examples/platform-tor.json"),
                 str(root / "examples/factory-default.json"), str(path)],
                capture_output=True, text=True)
            line += f", switchd-sim {'rejects' if r.returncode != 0 else 'ACCEPTS'}"
            ok = ok and r.returncode != 0
        print(f"{'PASS' if ok else 'FAIL'} {line}")
        failures += not ok
    print(f"{failures} failures")
    return 1 if failures else 0


def main():
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    v = sub.add_parser("validate")
    v.add_argument("doc")
    v.set_defaults(func=cmd_validate)
    d = sub.add_parser("diff")
    d.add_argument("running")
    d.add_argument("candidate")
    d.set_defaults(func=cmd_diff)
    c = sub.add_parser("check-examples")
    c.add_argument("root")
    c.add_argument("--sim")
    c.set_defaults(func=cmd_check_examples)
    args = p.parse_args()
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
