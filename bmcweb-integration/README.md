# bmcweb integration (specification, no code yet)

**Status: specification only. On purpose.** bmcweb builds as one binary with
its own dependency set. Handler code written outside a real bmcweb build
would be the same trap the D-Bus daemon fell into: it looked plausible and
had five defects that only a real compile and run found. The next step is
`redfish-core/lib/switch_fabric.hpp`, written inside a bmcweb checkout and
tested with bmcweb's own unit-test harness.

## Resources

The switch is a standard Redfish `Fabric` / `Switch`.

| URI | Redfish type | Source |
|---|---|---|
| `/redfish/v1/Fabrics/Switch0` | `Fabric` | static |
| `/redfish/v1/Fabrics/Switch0/Switches/tor0` | `Switch` | `Configuration` on `/xyz/openbmc_project/network/switch/tor0` |
| `/redfish/v1/Fabrics/Switch0/Switches/tor0/Ports` | `PortCollection` | ObjectMapper subtree for `...Network.Switch.Port` |
| `.../Ports/cage1_1` | `Port` | `Port`, `Port.Ethernet`, `Port.VLAN` |
| `.../Ports/cage1_1/Metrics` | `PortMetrics` | `Port.Counters.Get` |
| `/redfish/v1/Chassis/<chassis>/NetworkAdapters/...` | not used | the switch is not a NIC |
| `.../Switches/tor0/Oem/OpenBMC/VLANs/<vid>` | OEM | `VLAN` objects (Redfish has no switch-VLAN schema) |
| `.../Switches/tor0/Oem/OpenBMC/LAGs/po1` | OEM | `LAG` objects |
| `/redfish/v1/Chassis/<c>/Sensors/<cage>_module_temp` | `Sensor` | the standard sensor path, no new code |

## Property mapping (Port)

| Redfish | D-Bus | Notes |
|---|---|---|
| `Id` | path leaf `cage1_1` | |
| `PortId` | `cage1/1` | |
| `InterfaceEnabled` | `Port.AdminState` == `.State.Up` | PATCH writes `AdminState` |
| `LinkStatus` | `Port.OperState` | `Up` → `LinkUp`, `Down` or `LowerLayerDown` → `LinkDown`, `NotPresent` → `NoLink` |
| `CurrentSpeedGbps` | `Port.Ethernet.NegotiatedSpeedMbps` / 1000 | |
| `Ethernet.FECMode` (Oem) | `Port.Ethernet.FEC` | Redfish `Port.v1_x` has no FEC enum yet; propose one upstream |
| `Status.State` | admin down → `Disabled`, else `Enabled` | |
| `Status.Health` | from `ForwardingBlockedReasons` and the health rollup | |
| `Oem.OpenBMC.ForwardingBlockedReasons` | `Port.ForwardingBlockedReasons` (value leaf) | The "why is my port not forwarding" answer |
| `Oem.OpenBMC.VLAN` | `Port.VLAN.*` | |
| `Links.ConnectedPorts` / `Links.Cables` | `Association.Definitions` `connected_to` | |

## Writes

- **PATCH a resource.** bmcweb sets the D-Bus property. That is a
  one-object commit in the daemon.
- **ETag.** `@odata.etag` of every switch resource is `"<Generation>"`.
  For `If-Match` on PATCH, read `Generation` first; if it differs, return
  412. For a race-free whole-document change, use the action below with
  `IfMatchGeneration`.
- **Actions on `Switch`:**
  - `#OemSwitch.ApplyConfiguration` with `{Document, ConfirmTimeoutSeconds, Force}`
    maps to `Configuration.Apply(Document, <session user>, "redfish", ...)`.
  - `#OemSwitch.ValidateConfiguration` maps to `Configuration.Validate`. It
    returns `@Message.ExtendedInfo` with one entry per diagnostic, and
    `RelatedProperties` set from the diagnostic path.
  - `#OemSwitch.Confirm` maps to `Configuration.Confirm(Generation, <session user>)`.
  - `#OemSwitch.Rollback` maps to `Configuration.Rollback(Generation, ...)`.
- **User.** Always the authenticated session's user name. Never take it
  from the request body.

## Errors

Every daemon failure arrives as the D-Bus error
`xyz.openbmc_project.Network.Switch.Error.<Name>`, with description
`SwitchConfig.1.0.<Name>: <text>`. Map it like this:

| Error name | HTTP | Redfish message |
|---|---|---|
| `PreconditionFailed` | 412 | `Base.PreconditionFailed` |
| `ConfirmPending`, `ConfirmRequired`, `ProtectedObjectChange` | 409 | `SwitchConfig.1.0.<Name>` |
| `FeatureNotSupported`, `NotSupported` | 400 | `SwitchConfig.1.0.<Name>` |
| `BackendApplyFailed`, `PersistFailed`, `InternalError` | 500 | `SwitchConfig.1.0.<Name>` |
| any other validation ID | 400 | `SwitchConfig.1.0.<Name>`, `RelatedProperties` from the path |

The registries in `schemas/registries/` must be installed into bmcweb's
registry set (`redfish-core/include/registries/`) under the OEM prefixes
`SwitchConfig` and `SwitchEvents`.

## Privileges

Reads need `Login`. Writes and actions need `ConfigureComponents` until a
dedicated `ConfigureSwitch` OEM privilege is agreed (see
`docs/threat-model.md`).

## Tests the handler must ship with

- Each mapping row above, against a mocked D-Bus response, in bmcweb's
  gtest style.
- Error-name to HTTP-status mapping for every row of the error table.
- An end-to-end run of bmcweb plus phosphor-switchd with the fake backend
  on a private bus. This reuses `test/integration/dbus_smoke.py`'s harness,
  driven over HTTP.
