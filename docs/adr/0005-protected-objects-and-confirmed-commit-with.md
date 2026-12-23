# ADR-0005: Protected objects and confirmed commit with auto-rollback

**Status:** Accepted

## Context

The BMC's own management path often runs through the switch it manages. A wrong VLAN or a downed port can cut the operator off with no way to undo it.

## Decision

The platform names protected ports, uplinks and the management VLAN. Changing a protected object requires `force` and always opens a confirm window; uplink changes always open a confirm window. If the client does not call `Confirm` before the deadline, the engine commits the previous configuration back (`ConfigurationRolledBack`). No other commit is accepted while a confirm is pending.

## Consequences

- An operator who locks themselves out gets the switch back automatically.
- Clients must implement the confirm step; Redfish exposes it as an action.
- See ADR-0009 for why single-property writes cannot use this path.
