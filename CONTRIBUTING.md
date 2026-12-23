# Contributing

## Before you start

Read `docs/ARCHITECTURE.md` and the ADRs in `docs/adr/`. If your change
contradicts an ADR, write a new ADR that supersedes it first.

## Build and test

```bash
ci/run-unit.sh plain
```

```bash
ci/run-unit.sh asan
```

The D-Bus daemons need sdbusplus, phosphor-logging and
phosphor-dbus-interfaces. `ci/build-openbmc-deps.sh` builds pinned versions
into `/usr/local`; then run:

```bash
ci/run-unit.sh dbus
```

That also runs `test/integration/dbus_smoke.py`. It starts the daemon on a
private bus and checks behaviour, plus the D-Bus contract against `yaml/`.

## Rules CI enforces

- `tools/check_layering.py`: the core and the backends never include D-Bus,
  boost or another backend.
- `tools/check_registry.py`: every message ID in `registry.hpp` exists in
  `schemas/registries/`, and vice versa.
- `tools/check_yaml.sh`: every YAML file generates with sdbus++.
- `tools/swcfg.py check-examples`: examples pass the schemas; every invalid
  document fails both the schema and the real parser.
- `dbus_smoke.py`: the published D-Bus API equals `yaml/`.
- `clang-format --dry-run --Werror` on all C++.

## Adding a configuration feature: the 7-layer checklist

A feature is not done until every layer agrees:

1. **Model.** `libswitchcore/include/switchcore/types.hpp`, plus JSON
   (de)serialization in `json.cpp`.
2. **Schema.** `schemas/switch-config.schema.json`, plus an invalid example
   in `test/data/invalid/`.
3. **Validation.** Rules in `validator.cpp`, with message IDs in
   `registry.hpp` and in `schemas/registries/SwitchConfig.1.0.0.json`.
   Add a capability flag if not every backend can do it.
4. **Planning.** Ordering in `planner.cpp` if it creates dependencies.
5. **Backends.** Implement it, or return `NotSupported` and leave the
   capability unset. Extend `test/conformance/`.
6. **D-Bus.** YAML in `yaml/`, plus the property or method in
   `dbus_service.cpp`. The contract check fails until both match.
7. **Redfish.** The mapping in `bmcweb-integration/`.

Tests go with each layer, in the same commit.

## Adding a backend

1. Create `backends/<name>/` with `include/switchbe/<name>_backend.hpp`,
   `src/`, `meson.build` and `README.md`. The README holds a method-status
   table, like the switchdev one.
2. Implement `switchcore::Backend`. Report honest `Capabilities`. Return
   `NotSupported` for anything you don't do.
3. `warmReattach()` must never reinitialise a forwarding ASIC.
4. Add a case to `test/conformance/backend_conformance.cpp`. Gate it with
   an environment variable if it needs hardware.
5. Wire it into `phosphor-switchd/src/backend_factory.cpp` and add a
   `meson.options` feature for it.

## D-Bus pitfall: setters must capture trivially copyable values

`sdbusplus::asio::dbus_interface::register_property_rw()` passes the setter
as `CallbackTypeSet(f), std::move(f)` in one argument list. GCC evaluates
arguments right to left, so the D-Bus Set path gets a moved-from closure. A
captured `std::string` is then empty, and a captured `std::function` throws
`bad_function_call`. Capture `this`, integers and pointers into stable
storage only. See `DbusService::addPort()`.

## Commits

One logical change per commit, with a subject in the imperative. Explain
*why* in the body. Every source file carries
`// SPDX-License-Identifier: Apache-2.0`.
