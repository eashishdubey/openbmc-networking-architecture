#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Enforce the dependency rules in ARCHITECTURE.md section 3.

    libswitchcore   may include: std, nlohmann, openssl, switchcore/*
    libtransceiver  may include: std, linux uapi, transceiver/*
    backends/<x>    may include: the above + switchbe/* + its own SDK
                    must NOT include sdbusplus, phosphor-logging, boost
    nothing below phosphor-switchd may include sdbusplus or bmcweb headers

The point: the core stays host-buildable and testable, and no vendor SDK or
D-Bus type leaks across the backend line (ADR-0003, ADR-0010).
"""
import pathlib
import re
import sys

root = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else ".")
INCLUDE = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]', re.M)

FORBIDDEN_EVERYWHERE_BELOW_DAEMON = ("sdbusplus/", "phosphor-logging/",
                                     "boost/", "bmcweb", "redfish-core")
RULES = {
    "libswitchcore": {
        "forbid": FORBIDDEN_EVERYWHERE_BELOW_DAEMON + ("switchbe/",
                                                       "transceiver/",
                                                       "hiredis", "sai"),
    },
    "libtransceiver": {
        "forbid": FORBIDDEN_EVERYWHERE_BELOW_DAEMON + ("switchcore/",
                                                       "switchbe/"),
    },
    "backends": {
        "forbid": FORBIDDEN_EVERYWHERE_BELOW_DAEMON + ("transceiver/",),
    },
}

errors = []
for top, rule in RULES.items():
    for path in (root / top).rglob("*"):
        if path.suffix not in (".hpp", ".cpp", ".h", ".cc"):
            continue
        for inc in INCLUDE.findall(path.read_text(errors="replace")):
            if any(inc.startswith(f) or f in inc for f in rule["forbid"]):
                errors.append(f"{path.relative_to(root)}: forbidden #include <{inc}>")

# A backend must not include another backend's headers.
for path in (root / "backends").rglob("*.[ch]pp"):
    own = path.relative_to(root / "backends").parts[0]
    for inc in INCLUDE.findall(path.read_text(errors="replace")):
        m = re.match(r"switchbe/(\w+?)_", inc)
        if m and m.group(1) not in (own,) and not inc.startswith("switchbe/netlink"):
            errors.append(f"{path.relative_to(root)}: cross-backend include <{inc}>")

for e in errors:
    print(e, file=sys.stderr)
print(f"layering: {len(errors)} violations")
sys.exit(1 if errors else 0)
