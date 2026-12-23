# Architecture Decision Records

| ADR | Decision | Status |
|---|---|---|
| [0001](0001-the-bmc-owns-switch-intent-observation.md) | The BMC owns switch intent, observation and trust, never forwarding | Accepted |
| [0002](0002-one-owner-daemon-phosphor-switchd.md) | One owner daemon: phosphor-switchd | Accepted |
| [0003](0003-backends-behind-a-capability-reporting-interface.md) | Backends behind a capability-reporting interface | Accepted |
| [0004](0004-the-whole-configuration-document-is-the.md) | The whole configuration document is the unit of change, stored as signed generations | Accepted |
| [0005](0005-protected-objects-and-confirmed-commit-with.md) | Protected objects and confirmed commit with auto-rollback | Accepted |
| [0006](0006-vlan-membership-is-authoritative-on-the.md) | VLAN membership is authoritative on the port side | Accepted |
| [0007](0007-physical-port-keys-are-the-only.md) | Physical port keys are the only identity crossing the backend line | Accepted |
| [0008](0008-transceiver-management-is-a-separate-daemon.md) | Transceiver management is a separate daemon | Accepted |
| [0009](0009-single-property-writes-that-need-a-confirmed.md) | Single-property writes that need a confirmed commit are refused | Accepted |
| [0010](0010-pure-core-library-monorepo-now-split.md) | Pure core library; monorepo now, split when upstreaming | Accepted |
| [0011](0011-redfish-extends-upstream-fabric-model.md) | Redfish extends bmcweb's Fabric model; writes are document commits | Accepted |

New ADRs: copy the format, take the next number, and link it here. An ADR is superseded, never edited into a different decision.
