# bmcweb integration

Redfish for the switch, as a change to bmcweb itself. It is built inside a
real bmcweb build, unit-tested in bmcweb's gtest harness, and tested end to
end against phosphor-switchd and the ObjectMapper over HTTP.

| What | Where | Verified by |
|---|---|---|
| Handler | `redfish-core/lib/ethernet_switch.hpp` (new file) | compiles in bmcweb at `BMCWEB_COMMIT`, no warnings at `warning_level=3` |
| Hooks into upstream | `patches/0001-fabric-dispatch-ethernet-switches.patch`: `fabric.hpp`, `switch_port.hpp`, `redfish.cpp`, `test/meson.build`, +44/−12 lines | upstream `fabric_test` still passes |
| Unit tests | `test/redfish-core/lib/ethernet_switch_test.cpp` | 34 cases in bmcweb's harness |
| End to end | `../test/integration/redfish_smoke.py` | 36 checks: bmcweb + mapperx + phosphor-switchd (fake backend) on a private bus |
| Style | `.clang-format` copied from bmcweb | clang-format 21 `--dry-run --Werror` in CI |

## Apply and build

Start from a bmcweb checkout:

```bash
git clone https://github.com/openbmc/bmcweb.git
```

Check out the pinned commit:

```bash
git -C bmcweb checkout $(cat bmcweb-integration/BMCWEB_COMMIT)
```

Apply the integration:

```bash
bmcweb-integration/apply.sh bmcweb
```

Build as usual. The `redfish` CI job builds with auth and TLS disabled, for
the test only. The end-to-end test needs `systemd-socket-activate`, a
`mapperx` from phosphor-objmgr and `phosphor-switchd`:

```bash
python3 test/integration/redfish_smoke.py <bmcweb> <mapperx> <phosphor-switchd> .
```

## Design (ADR-0011)

**Extend upstream's Fabric model; don't add a parallel one.** bmcweb
already serves `/redfish/v1/Fabrics/<fabric>/Switches/<id>` and its `Ports`,
but only for PCIe switches. It finds them in inventory and serves them
read-only. A second handler on the same URLs would collide in bmcweb's
router. Instead:

- **Discovery.** Upstream's switch search now matches either
  `Inventory.Item.PCIeSwitch` or `Network.Switch.Configuration`, searching
  under `/xyz/openbmc_project`.
- **Dispatch.** GET handlers dispatch on the switch's D-Bus path: under
  `/xyz/openbmc_project/network/switch/` means Ethernet, anything else is
  upstream's unchanged PCIe path.
- **New routes.** PATCH on a Port and the four OEM actions are new routes
  in `ethernet_switch.hpp`. They answer only for Ethernet switches.

**Every write is a whole-document commit.** The handler never uses
per-property D-Bus `Set`. A Port PATCH works like this:
1. Read the running document. It carries its own `generation`.
2. Edit that port's entry.
3. Call `Configuration.Apply` with `IfMatchGeneration` set to that
   generation.

So:
- A multi-property PATCH is atomic and is one generation.
- Property order doesn't matter. "Mode=Access, AccessVLAN=10" can't fail
  half-applied.
- A concurrent change yields 412, not a silent overwrite.
- Changing `Mode` drops the fields the new mode doesn't use, unless the same
  PATCH sets them.

**Typed reads for `Port.VLAN`.** bmcweb decodes properties into a fixed
`DbusVariantType`, which has no `a(qq)` (`AllowedVLANs`). A `GetAll` of that
interface would fail to decode, so the handler reads the four VLAN
properties with typed `Get`. The alternative, adding `a(qq)` to the global
variant, costs every bmcweb translation unit.

## Resources

| URI | Source |
|---|---|
| `/redfish/v1/Fabrics/fabric/Switches` | upstream collection, now includes Ethernet switches |
| `.../Switches/tor0` | `Configuration` properties + `Get` |
| `.../Switches/tor0/Ports` | children of `<switch>/port` with `Network.Switch.Port` |
| `.../Ports/cage5_1` | `Port`, `Port.Ethernet` (GetAll), `Port.VLAN` (typed Get) |
| `.../Ports/cage5_1/Metrics` | `Port.Counters.Get` |

### Switch

| Redfish | D-Bus |
|---|---|
| `SwitchType` | `"Ethernet"` |
| `Status.Health` | `Warning` while a confirm is pending, else `OK` |
| `Oem.OpenBMC.ConfigurationGeneration` | `Configuration.Generation` |
| `Oem.OpenBMC.PendingConfirmGeneration` | `Configuration.PendingConfirmGeneration` (`null` when none) |
| `Oem.OpenBMC.Backend` | `Configuration.BackendName` |
| `Oem.OpenBMC.Configuration` | `Configuration.Get()`: the running document, ready to edit and apply |

### Port

| Redfish | D-Bus |
|---|---|
| `Id` | path leaf, `cage5_1` |
| `PortId` | `cage5/1` |
| `PortProtocol` | `"Ethernet"` |
| `InterfaceEnabled` (R/W) | `Port.AdminState == Up` |
| `Status.State` | `Enabled` / `Disabled` from admin state |
| `Status.Health` | `Warning` if enabled and `ForwardingBlockedReasons` is non-empty |
| `LinkStatus` | `OperState`: `Up` → `LinkUp`; `Down`, `LowerLayerDown`, `Testing` → `LinkDown`; `NotPresent` → `NoLink` |
| `CurrentSpeedGbps` | `Port.Ethernet.NegotiatedSpeedMbps / 1000`, omitted when 0 |
| `Description` (R/W) | `Port.Description` |
| `Oem.OpenBMC.MTU` (R/W) | `Port.MTU` |
| `Oem.OpenBMC.ConfiguredSpeedMbps`, `FEC`, `AutoNegotiation` | `Port.Ethernet` |
| `Oem.OpenBMC.ForwardingBlockedReasons` | `Port.ForwardingBlockedReasons` (enum leaf names) |
| `Oem.OpenBMC.VLAN.{Mode, AccessVLAN, NativeVLAN}` (R/W) | `Port.VLAN` |
| `Oem.OpenBMC.VLAN.AllowedVLANs` (R/W) | `Port.VLAN.AllowedVLANs` as `[{"Start":10,"End":20}]` |

### PortMetrics

The counter names are the contract in `switchcore::counterNames`. The
backend conformance suite enforces them.

| Redfish | Counter |
|---|---|
| `RXBytes`, `TXBytes` | `InOctets`, `OutOctets` |
| `RXErrors`, `TXErrors` | `InErrors`, `OutErrors` |
| `Networking.RXFrames`, `TXFrames` | `InPkts`, `OutPkts` |
| `Networking.RXDiscards`, `TXDiscards` | `InDiscards`, `OutDiscards` |
| `Networking.RXFCSErrors` | `FCSErrors` |

### OEM actions on the Switch

The target is `.../Switches/tor0/Actions/Oem/OpenBMCSwitch.<Name>`.

| Action | Body | D-Bus | Response |
|---|---|---|---|
| `ValidateConfiguration` | `{Configuration}` | `Validate` | `{Valid, Diagnostics:[{Severity, MessageId, Path, Message}]}` |
| `ApplyConfiguration` | `{Configuration, ConfirmTimeoutSeconds?, Force?, IfMatchGeneration?}` | `Apply` | `{Generation, ConfirmRequired}` |
| `Confirm` | `{Generation}` | `Confirm` | Base `Success` |
| `Rollback` | `{Generation}` | `Rollback` | `{Generation}` (the new one) |

`User` is always the authenticated session's user (`anonymous` without a
session) and `Source` is `redfish`. Neither is taken from the body.

## Errors

phosphor-switchd names every error
`xyz.openbmc_project.Network.Switch.Error.<Id>`, with description
`SwitchConfig.1.0.<Id>: <text>`. The handler returns it as
`@Message.ExtendedInfo` with `MessageId` `SwitchConfig.1.0.<Id>`:

| Id | HTTP |
|---|---|
| `PreconditionFailed` | 412 |
| `ConfirmPending`, `ConfirmRequired`, `NoPendingConfirm`, `ProtectedObjectChange`, `ManagementVLANRemoval` | 409 |
| `GenerationNotFound` | 404 |
| `BackendApplyFailed`, `PersistFailed`, `InternalError`, `RollbackIncomplete`, `ConfigurationCorrupt` | 500 |
| any other (validation) | 400 |
| a D-Bus error not from phosphor-switchd | 500 `Base.InternalError` |

## Not done

- **Message registry.** The `SwitchConfig` and `SwitchEvents` registries
  (`schemas/registries/`) are not yet served at `/redfish/v1/Registries`.
  bmcweb generates registry headers with `scripts/parse_registries.py`, and
  that step isn't wired up. Messages carry their full text, so clients work
  without it, but a strict client may try to resolve `SwitchConfig.1.0.*`.
- **CSDL.** The OEM JSON Schema is in `schemas/redfish/`. The CSDL that
  bmcweb serves at `/redfish/v1/$metadata` is not written, so the Redfish
  Service Validator will flag the OEM properties.
- **Privileges.** Writes use the generated `patchPort` and `postSwitch`
  privileges (`ConfigureComponents`). A dedicated privilege is an open item
  in `docs/threat-model.md`.
- **ETag.** bmcweb's own ETag (a hash of the GET body) works for `If-Match`
  on PATCH. `IfMatchGeneration` is the race-free form for whole documents.
- **Read-only PCIe ports.** PATCH or actions on a PCIe switch return 404
  ("Switch not found"), not 405.
- **Not yet run:** the Redfish Service Validator, clang-tidy, and a real
  BMC image.
