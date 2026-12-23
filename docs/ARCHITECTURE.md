# Architecture

The BMC is the **management authority** for the platform's top-of-rack switch.
It owns what the switch should do (intent), what it is doing (observation) and
whether it can be believed (trust). It never forwards packets (ADR-0001).

## 1. Planes

```
           Redfish / IPMI clients
                    |
   +----------------v-----------------+   BMC (OpenBMC)
   | bmcweb  --D-Bus-->  phosphor-switchd ----> backend ----+
   |                       |   ^                            |  management
   | phosphor-transceiverd |   | drift, state, events       |  plane
   |    (I2C, optics)      v   |                            |
   |                phosphor-logging                        |
   +--------------------------------------------------------+
                                               | netlink / CONFIG_DB / SAI
   +-------------------------------------------v------------+
   | switch ASIC (+ optional switch CPU running SONiC/DENT) |  data plane
   +--------------------------------------------------------+
```

The data plane forwards on its own. A BMC reboot, update or crash costs
management for a few seconds and no traffic.

## 2. The commit pipeline

Every change goes through one pipeline in `libswitchcore`, whether it arrives
as a whole document (`Configuration.Apply`), a property write or a
Create/Delete:

1. **Build the candidate.** A whole `SwitchConfig` document is the running
   configuration plus the change. Absent ports are default ports.
2. **Validate** (`validator.cpp`):
   - **Schema and structure.** The parser is strict and rejects unknown keys.
   - **Semantics.** VLAN references, modes, LAG membership, MTU.
   - **Capability.** The backend must support every feature used.
   - **Safety.** Protected objects, uplinks and the management VLAN.
   The result is a list of diagnostics, each with a registry message ID and
   a document path.
3. **Plan** (`planner.cpp`). Diff the running document against the candidate
   and produce operations in dependency order:
   1. remove LAGs
   2. release departing members
   3. breakout
   4. create VLANs
   5. ports
   6. LAGs
   7. remove VLANs
   8. STP
4. **Apply** (`execute`). Stop at the first error, then run the inverse plan
   in best-effort mode. If the undo also fails, set `needsReconcile` and
   emit `RollbackIncomplete`.
5. **Persist** (`store.cpp`). Write generation N+1 atomically and HMAC-sign
   it. If persisting fails, undo the hardware change.
6. **Publish.** Audit record, `ConfigurationCommitted` event, D-Bus property
   refresh.
7. **Confirm** (optional). Touching a protected object or uplink, or an
   explicit timeout, opens a confirm window. An unconfirmed window rolls back
   on the daemon's 1-second tick (ADR-0005).

`Reconciler` covers the two ways hardware and intent diverge:
- **`warmStart`:** at BMC boot, apply only the difference.
- **`periodic`:** check for drift every 60 s. Drift is a security signal: it
  means something other than this daemon programmed the switch.

## 3. Components and dependency rules

| Layer | May depend on | Must not depend on |
|---|---|---|
| `libswitchcore` | std, nlohmann_json, OpenSSL | D-Bus, boost, any backend, any vendor SDK |
| `backends/*` | libswitchcore, its own SDK | D-Bus, boost, other backends |
| `libtransceiver` | std, Linux UAPI | libswitchcore, D-Bus |
| `phosphor-switchd` | all of the above, sdbusplus, phosphor-logging | — |
| `phosphor-transceiverd` | libtransceiver, sdbusplus | libswitchcore |

`tools/check_layering.py` enforces this as a meson test.

## 4. D-Bus model

Defined in `yaml/` and checked against the live daemon by
`test/integration/dbus_smoke.py`. All paths are under
`/xyz/openbmc_project/network/switch/<SwitchId>`.

| Object | Interfaces |
|---|---|
| `.` | `Configuration` (Generation, PendingConfirmGeneration, Get, Validate, Apply, Confirm, Rollback, ListGenerations), `VLAN.Create`, `LAG.Create` |
| `port/<cage>_<n>` | `Port`, `Port.Ethernet`, `Port.VLAN`, `Port.Counters`, `Association.Definitions` (`connected_to` → inventory cage) |
| `vlan/<vid>` | `VLAN`, `Object.Delete` |
| `lag/po<n>` | `LAG`, `Object.Delete` |
| inventory `.../switch/<id>/<cage>/transceiver` | `Inventory.Item`, `Decorator.Asset`, `Transceiver`, plus a `Sensor.Value` for temperature |

**Errors.** Every failure is a D-Bus error named
`xyz.openbmc_project.Network.Switch.Error.<MessageId>`. Its description reads
`"<RegistryPrefix>.1.0.<MessageId>: <text>"`, so bmcweb maps it straight to a
`SwitchConfig` registry message.

**Writes.** A property write is a one-object commit. If it would need a
confirmed commit it is refused with `ConfirmRequired`; use `Apply` instead
(ADR-0009).

## 5. Redfish (`bmcweb-integration/`, ADR-0011)

The switch is a member of bmcweb's existing
`/redfish/v1/Fabrics/<fabric>/Switches` collection, next to any PCIe
switches. Upstream's handlers dispatch to `ethernet_switch.hpp` when the
switch's D-Bus path is under `/xyz/openbmc_project/network/switch/`.

| Redfish | D-Bus |
|---|---|
| `GET .../Switches/tor0` | `Configuration` properties + `Get()` (embedded as `Oem.OpenBMC.Configuration`) |
| `GET .../Ports/cage5_1` | `Port`, `Port.Ethernet`, `Port.VLAN` |
| `PATCH .../Ports/cage5_1` | read document, edit, `Apply(IfMatchGeneration)`: one atomic commit |
| `POST .../Actions/Oem/OpenBMCSwitch.{ValidateConfiguration,ApplyConfiguration,Confirm,Rollback}` | the method of the same name |
| `@Message.ExtendedInfo` | `SwitchConfig.1.0.<Id>` from the D-Bus error name; status per the table in `bmcweb-integration/README.md` |

`test/integration/redfish_smoke.py` checks all of this over HTTP against a
real bmcweb, the ObjectMapper and phosphor-switchd.

## 6. State and persistence

| What | Where | Lifetime |
|---|---|---|
| Configuration generations | `/var/lib/phosphor-switchd/generations/gen-<20 digits>.json` + `.sig` | last 10 kept |
| Audit log | `/var/lib/phosphor-switchd/audit.log` (JSON lines, append-only) | rotated by the platform |
| Telemetry (counters, oper state) | memory only | never persisted |
| Platform, factory default, backend wiring | `/usr/share/phosphor-switchd/*.json`, from the machine layer | image |

## 7. Failure modes

| Failure | Behaviour |
|---|---|
| BMC reboots | ASIC keeps forwarding. On start: load the newest valid generation, warm-reattach, apply only the difference. |
| Backend rejects an operation mid-plan | Inverse plan restores the previous state. The commit fails with `BackendApplyFailed`. |
| Undo also fails | `RollbackIncomplete`. A reconcile pass is scheduled on the next tick. |
| Flash write fails | Hardware change is undone; `PersistFailed`. |
| Newest generation corrupt or tampered | Skipped, `ConfigurationCorrupt` logged, previous generation used. |
| Operator locks themselves out | Confirm window expires and the previous generation is committed back. |
| Someone reprograms the switch CPU directly | Periodic drift check: `ConfigurationDriftDetected` (Critical), then revert or alert, per policy. |
| Hung optic on a shared I2C bus | Module isolated after 3 failures; other cages keep being polled. |
| Port flapping | After 5 transitions in 10 s, one `PortFlapDampened` event, then quiet for 30 s. |
