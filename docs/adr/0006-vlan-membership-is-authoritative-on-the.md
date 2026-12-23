# ADR-0006: VLAN membership is authoritative on the port side

**Status:** Accepted

## Context

Membership can be modelled from the VLAN (`Members` list) or from the port (`Mode`, `AccessVLAN`, `AllowedVLANs`). Making both writable creates two sources of truth.

## Decision

Ports (and LAGs) own their VLAN configuration. `VLAN.Members` is a read-only derived view. LAG members carry no L2 configuration of their own; the LAG does.

## Consequences

- One write path per fact; no reconciliation between two views.
- Matches how switchdev, SONiC and SAI program membership.
- Redfish clients that think in VLAN-centric terms need bmcweb to translate.
