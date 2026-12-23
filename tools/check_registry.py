#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Fail if libswitchcore's message IDs and the Redfish registries diverge.

Every ID in libswitchcore/include/switchcore/registry.hpp must exist in
schemas/registries/<Prefix>.1.0.0.json, and every registry message must be
used by the code (an unused message is a promise the BMC never keeps).
"""
import json
import pathlib
import re
import sys

root = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else ".")
header = (root / "libswitchcore/include/switchcore/registry.hpp").read_text()
ids = set(re.findall(r'"((?:SwitchConfig|SwitchEvents)\.1\.0\.\w+)"', header))

errors = []
registered = set()
for path in sorted((root / "schemas/registries").glob("*.json")):
    reg = json.loads(path.read_text())
    prefix = reg["RegistryPrefix"]
    major_minor = ".".join(reg["RegistryVersion"].split(".")[:2])
    for name, m in reg["Messages"].items():
        registered.add(f"{prefix}.{major_minor}.{name}")
        nargs = len(re.findall(r"%\d", m["Message"]))
        if nargs != m["NumberOfArgs"] or nargs != len(m["ParamTypes"]):
            errors.append(f"{path.name}:{name}: %N count {nargs} != "
                          f"NumberOfArgs {m['NumberOfArgs']}")
        if m["MessageSeverity"] not in ("OK", "Warning", "Critical"):
            errors.append(f"{path.name}:{name}: bad severity")

for missing in sorted(ids - registered):
    errors.append(f"used in code, missing from registry: {missing}")
for unused in sorted(registered - ids):
    errors.append(f"in registry, not in registry.hpp: {unused}")

for e in errors:
    print(e, file=sys.stderr)
print(f"{len(ids)} message IDs checked, {len(errors)} problems")
sys.exit(1 if errors else 0)
