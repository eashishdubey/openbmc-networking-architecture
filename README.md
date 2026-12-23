# openbmc-networking-architecture

**The BMC as Switch Authority**: OpenBMC-based management of a platform's
host CPUs and its top-of-rack Ethernet switch, where the BMC owns switch
*intent, observation and trust* and never sits in the forwarding path.

The BMC holds the desired configuration of the switch: VLANs, ports, LAGs,
STP, breakout and storm control. It validates every change, programs the
switch through a backend, persists signed configuration generations, rolls
back automatically if a risky change is not confirmed, and reports drift.
The ASIC keeps forwarding when the BMC restarts.

## Layout

| Path | What it is | Depends on |
|---|---|---|
| `libswitchcore/` | Pure C++23 core: model, validator, planner, commit engine, store, reconciler, observability | std, nlohmann_json, OpenSSL |
| `backends/fake/` | Reference backend with fault injection | libswitchcore |
| `backends/switchdev/` | Linux switchdev over raw rtnetlink (bridge VLANs, bonds) | libswitchcore |
| `backends/swss/` | SONiC CONFIG_DB projection, minimal diffs (hiredis optional) | libswitchcore |
| `backends/sai/` | Skeleton with the SAI mapping only; enabling it fails the build on purpose | — |
| `libtransceiver/` | CMIS / SFF-8636 parsing, I2C poll scheduler with isolation | std |
| `phosphor-switchd/` | Owner daemon (D-Bus, phosphor-logging) and `switchd-sim` host CLI | all of the above + sdbusplus |
| `phosphor-transceiverd/` | Optics daemon: presence, inventory, DOM, temperature sensors | libtransceiver + sdbusplus |
| `yaml/` | D-Bus interfaces in phosphor-dbus-interfaces format (sdbus++-valid, contract-checked against the running daemon) | — |
| `schemas/` | JSON Schemas for the config document and platform description; Redfish message registries | — |
| `examples/` | Platform description, factory default, tenant config, backend configs | — |
| `test/` | gtest unit tests, parameterized backend conformance suite | gtest |
| `tools/` | `swcfg.py` (validate, diff), contract, registry, layering and YAML checkers, all run as meson tests | python3 |
| `ci/`, `.github/` | Pinned OpenBMC dependency build, unit/ASan/D-Bus/netdevsim/lint jobs | — |
| `meta-switch-authority/` | Yocto layer: recipe (two packages), package group, kernel config fragment | — |
| `bmcweb-integration/` | Redfish handler for bmcweb (`ethernet_switch.hpp`), hook patch against a pinned bmcweb commit, unit tests, `apply.sh` | — |
| `docs/` | `ARCHITECTURE.md`, `threat-model.md`, `adr/` (10 decisions) | — |

The layering is enforced, not just intended. The core and the backends never
include D-Bus, phosphor-logging or boost headers, and one backend never
includes another's (`tools/check_layering.py`).

## Build and test on a host (no BMC needed)

```bash
meson setup build -Ddbus=disabled
```

```bash
meson test -C build
```

Run the commit pipeline from a shell:

```bash
build/phosphor-switchd/switchd-sim plan examples/platform-tor.json examples/factory-default.json examples/tenant-example.json
```

Sanitizer build (GCC 13 emits false-positive `array-bounds` and
`stringop-overread` warnings inside libstdc++ under ASan; silence them only here):

```bash
meson setup build-asan -Ddbus=disabled -Db_sanitize=address,undefined -Db_lundef=false "-Dcpp_args=-Wno-array-bounds -Wno-stringop-overread"
```

Toolchain floor: GCC 13 (OpenBMC scarthgap), so no `<print>`.

## Status: what is and is not verified

| Component | State |
|---|---|
| libswitchcore, fake backend, libtransceiver | Built with `-Werror`; 130 gtest cases pass (9 switchdev cases skip without netdevsim), also under ASan and UBSan |
| SWSS backend | Built; CONFIG_DB projection and diff tested against an in-memory Redis. **Not run against a real SONiC.** |
| switchdev backend | All 9 conformance cases pass in CI on a real kernel (netdevsim ports, kernel bridge and bond). That run found and fixed 3 bugs. **Not run on a switchdev ASIC driver**: netdevsim exercises the netlink programming, not hardware offload |
| phosphor-switchd | Compiles against sdbusplus, phosphor-logging and phosphor-dbus-interfaces built from source; `test/integration/dbus_smoke.py` drives the running daemon on a private bus (21 checks: writes, validation errors as D-Bus error names, confirm and auto-rollback, restart persistence) |
| phosphor-transceiverd | Compiles and links. **Not run**: needs real I2C and a presence CPLD |
| D-Bus YAML | sdbus++ generates every file; `dbus_smoke.py` checks the live daemon's introspection against it (names, signatures, writability, enum values) |
| JSON Schemas | Agree with the C++ parser in both directions (`swcfg.py check-examples --sim`) |
| Yocto layer | Written. **Not built with bitbake**; first build in an OpenBMC tree will need small fixes |
| bmcweb Redfish handler | Built inside bmcweb at a pinned commit. 34 unit tests in bmcweb's harness; upstream `fabric_test` still passes. `test/integration/redfish_smoke.py` passes 39 checks against real bmcweb + ObjectMapper + phosphor-switchd over HTTP. **Not run:** Redfish Service Validator (no CSDL yet), clang-tidy, a real BMC image |

Start with [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md), then the
[ADRs](docs/adr/README.md). [`CONTRIBUTING.md`](CONTRIBUTING.md) has the 7-layer
checklist for adding a feature and the rules CI enforces.

## Design rules (short form)

1. A single owner daemon. Every write goes through validate → plan → apply →
   persist → publish.
2. The whole document is the unit of change. Applying it is idempotent, and
   a port that is absent means a port in its default state.
3. Backends report capabilities. Validation refuses what the backend cannot
   honour instead of failing halfway through.
4. Changes to protected ports or the management VLAN need `force` and a
   confirmed commit. An unconfirmed commit rolls back on a timer.
5. Configuration generations are HMAC-signed and written atomically. A
   corrupt generation is skipped and logged.
6. Drift between the BMC's intent and the switch is a security signal and is
   reported as such.

License: Apache-2.0 (SPDX headers in every source file).
