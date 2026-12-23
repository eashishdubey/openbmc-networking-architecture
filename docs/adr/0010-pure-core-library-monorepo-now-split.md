# ADR-0010: Pure core library; monorepo now, split when upstreaming

**Status:** Accepted

## Context

OpenBMC repositories are split per component, and the D-Bus stack (sdbusplus, phosphor-logging) is awkward to build on a developer machine.

## Decision

All logic lives in `libswitchcore`: C++23, depending only on the standard library, nlohmann_json and OpenSSL. Backends depend on it, not on D-Bus. The daemons are thin adapters. `tools/check_layering.py` enforces this in CI. Everything lives in one repository until the D-Bus API stabilises; then `yaml/` goes to phosphor-dbus-interfaces, `bmcweb-integration/` to bmcweb, `meta-switch-authority/` to a meta layer, and the rest to `openbmc/phosphor-switchd`.

## Consequences

- 130 unit and conformance tests run on any Linux host in seconds, with sanitizers.
- A change across the D-Bus boundary is one commit while the design is moving.
- The split must happen before upstream review; the layering rules keep it mechanical.
