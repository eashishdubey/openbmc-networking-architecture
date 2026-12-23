#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Compare a live D-Bus object's introspection with the interface YAML.

Used by test/integration/dbus_smoke.py. Checks, for every interface under
xyz.openbmc_project.Network.Switch that the object implements:
  - every YAML property exists with the same signature and writability,
    and the daemon publishes no property the YAML does not declare
  - every YAML method exists with the same in/out signatures, and vice versa
  - enum-typed property values are values the YAML declares
"""
import pathlib
import re
import xml.etree.ElementTree as ET

import yaml

PREFIX = "xyz.openbmc_project.Network.Switch"
BASIC = {"byte": "y", "boolean": "b", "int16": "n", "uint16": "q",
         "int32": "i", "uint32": "u", "int64": "x", "uint64": "t",
         "double": "d", "string": "s", "object_path": "o", "size": "t",
         "unixfd": "h", "signature": "g"}


def split_args(s):
    depth, cur, out = 0, "", []
    for ch in s:
        if ch == "," and depth == 0:
            out.append(cur.strip())
            cur = ""
            continue
        depth += ch == "["
        depth -= ch == "]"
        cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def signature(t):
    t = t.strip()
    if t in BASIC:
        return BASIC[t]
    m = re.fullmatch(r"(\w+)\[(.*)\]", t)
    if not m:
        raise ValueError(f"unknown type {t}")
    kind, inner = m.groups()
    if kind == "enum":
        return "s"
    args = split_args(inner)
    if kind == "array":
        return "a" + signature(args[0])
    if kind == "struct":
        return "(" + "".join(signature(a) for a in args) + ")"
    if kind == "dict":
        return "a{" + signature(args[0]) + signature(args[1]) + "}"
    if kind == "set":
        return "a" + signature(args[0])
    raise ValueError(f"unknown type {t}")


def load_yaml(root, iface):
    rel = iface[len("xyz.openbmc_project."):].replace(".", "/")
    path = pathlib.Path(root) / "yaml/xyz/openbmc_project" / f"{rel}.interface.yaml"
    return yaml.safe_load(path.read_text()) if path.exists() else None


def enum_values(spec, iface, type_str):
    m = re.search(r"enum\[self\.(\w+)\]", type_str)
    if not m:
        return None
    for e in spec.get("enumerations", []):
        if e["name"] == m.group(1):
            return {f"{iface}.{e['name']}.{v['name']}" for v in e["values"]}
    return set()


def check(root, xml_text, values=None):
    """Return a list of contract violations. `values` maps
    (iface, property) -> live value, for enum checks."""
    problems = []
    node = ET.fromstring(xml_text)
    for el in node.findall("interface"):
        iface = el.get("name")
        if not iface.startswith(PREFIX):
            continue
        spec = load_yaml(root, iface)
        if spec is None:
            problems.append(f"{iface}: published but no YAML")
            continue
        live_props = {p.get("name"): p for p in el.findall("property")}
        live_methods = {m.get("name"): m for m in el.findall("method")}
        for p in spec.get("properties", []):
            name = p["name"]
            if name not in live_props:
                problems.append(f"{iface}.{name}: in YAML, not published")
                continue
            lp = live_props.pop(name)
            if lp.get("type") != signature(p["type"]):
                problems.append(f"{iface}.{name}: signature {lp.get('type')} != YAML {signature(p['type'])}")
            ro = "readonly" in p.get("flags", [])
            if (lp.get("access") == "read") != ro:
                problems.append(f"{iface}.{name}: access {lp.get('access')} but YAML readonly={ro}")
            allowed = enum_values(spec, iface, p["type"])
            if allowed is not None and values and (iface, name) in values:
                v = values[(iface, name)]
                for item in (v if isinstance(v, list) else [v]):
                    if item not in allowed:
                        problems.append(f"{iface}.{name}: value {item!r} not a YAML enum value")
        for extra in live_props:
            problems.append(f"{iface}.{extra}: published, not in YAML")
        for m in spec.get("methods", []):
            name = m["name"]
            if name not in live_methods:
                problems.append(f"{iface}.{name}(): in YAML, not published")
                continue
            lm = live_methods.pop(name)
            want_in = "".join(signature(a["type"]) for a in m.get("parameters", []))
            want_out = "".join(signature(a["type"]) for a in m.get("returns", []))
            got_in = "".join(a.get("type") for a in lm.findall("arg") if a.get("direction", "in") == "in")
            got_out = "".join(a.get("type") for a in lm.findall("arg") if a.get("direction") == "out")
            if (got_in, got_out) != (want_in, want_out):
                problems.append(f"{iface}.{name}(): ({got_in})->({got_out}) != YAML ({want_in})->({want_out})")
        for extra in live_methods:
            problems.append(f"{iface}.{extra}(): published, not in YAML")
    return problems
