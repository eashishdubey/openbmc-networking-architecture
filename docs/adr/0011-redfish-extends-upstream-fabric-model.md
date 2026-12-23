# ADR-0011: Redfish extends bmcweb's Fabric model; writes are document commits

**Status:** Accepted

## Context

The first Redfish specification for this project assumed
`/redfish/v1/Fabrics/<fabric>/Switches/<id>` was free to define. It is not.
bmcweb already serves those URIs, and their Ports, for PCIe switches found
in inventory (`Inventory.Item.PCIeSwitch`), read-only. A second handler on
the same routes would collide in bmcweb's router. A different fabric ID
would contradict upstream's one-Fabric-per-BMC design. Either would also be
rejected upstream.

Separately, Redfish PATCH is multi-property, while phosphor-switchd's
property writes are single-object commits. Some combinations are invalid
when half-applied. For example, Mode=Access plus AccessVLAN=10 fails if
AccessVLAN lands while the port is still in Trunk mode.

## Decision

1. **Extend upstream's Fabric model.** An Ethernet switch is one more
   member of upstream's Switch collection, discovered by
   `Network.Switch.Configuration`. Upstream's GET handlers dispatch on the
   D-Bus path: under `/xyz/openbmc_project/network/switch/` goes to
   `ethernet_switch.hpp`, anything else to the existing PCIe code. The
   change to upstream files is a small, reviewable hook (+44/−12 lines).
2. **Writes go through `Configuration.Apply`, never property `Set`.** A
   PATCH reads the running document (which carries its generation), edits
   it, and applies it with `IfMatchGeneration`. A PATCH is therefore
   atomic, order-independent, and loses races with a 412 rather than an
   overwrite.
3. **Ethernet-specific properties go under `Oem.OpenBMC`** (MTU, FEC, VLAN,
   ForwardingBlockedReasons). The schema is in `schemas/redfish/`. Standard
   properties are used wherever DMTF has one (InterfaceEnabled, LinkStatus,
   CurrentSpeedGbps, PortMetrics).

## Consequences

- PCIe switch behaviour is unchanged. Upstream's `fabric_test` passes
  unmodified.
- bmcweb depends on the configuration document format for PATCH. That
  format is versioned and schema-checked (`schemas/switch-config.schema.json`),
  like the D-Bus API.
- Single-property D-Bus writes stay available for other clients (IPMI OEM,
  busctl). ADR-0009 still governs them.
- OEM properties need CSDL before the Redfish Service Validator passes.
