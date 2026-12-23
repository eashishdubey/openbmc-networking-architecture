# Threat model

Scope: the BMC's control of the top-of-rack switch. Out of scope: generic
BMC hardening (covered by OpenBMC's own security work) and data-plane
attacks on tenant traffic.

## Assets

1. **Switch configuration integrity.** Who can reach which VLAN is tenant
   isolation.
2. **The BMC's management path.** Often runs through the switch it manages.
3. **Audit trail.** Who changed what, and when.
4. **Availability of forwarding.** Must not depend on the BMC (ADR-0001).

## Trust boundaries

| Boundary | Crossing | Control |
|---|---|---|
| Network → bmcweb | Redfish over TLS | bmcweb authentication; `NetworkAdmin`-style privilege for writes (to be defined in the bmcweb integration) |
| bmcweb → phosphor-switchd | D-Bus | Bus policy (`xyz.openbmc_project.Network.Switch.conf`): root only. The `User` argument is trusted, so only trusted services may call. |
| phosphor-switchd → switch | netlink, Redfish/Redis to a switch CPU, SAI | The BMC is the only intended writer. Drift detection reports any other writer. |
| Flash → phosphor-switchd | Configuration generations | HMAC-SHA256 per generation; key from the platform root of trust |

## Threats and mitigations

| # | Threat | Mitigation | Residual risk |
|---|---|---|---|
| T1 | Malicious or wrong configuration isolates the BMC | Protected objects need `force`; a confirmed commit auto-rolls back (ADR-0005) | A client that blindly confirms |
| T2 | Offline tampering with stored configuration (flash access) | HMAC per generation. Tampered generations are skipped and logged Critical. | NullSigner builds; the key extracted from the same flash. The production key must be sealed (TPM or the platform's RoT). |
| T3 | Another agent (compromised switch CPU, a debug shell) reprograms the ASIC | Periodic drift check, Critical event, optional auto-revert | Changes that revert themselves within one 60 s drift interval |
| T4 | Unauthorized D-Bus caller | D-Bus policy limits callers to root | Any compromised root service on the BMC |
| T5 | Repudiation | Audit record per commit (user, source, from/to generation, operations), kept apart from the clearable event log | Audit log on the same flash as the BMC; forward it off-box for real non-repudiation |
| T6 | Denial of management via event floods (flapping links) | Flap dampening; counters are a method call, not properties | — |
| T7 | Hung I2C device stalls management | Separate transceiver daemon, isolation after 3 failures, budgeted polling | Bus-level lockup needs a mux reset (platform-specific) |
| T8 | Resource exhaustion | systemd `MemoryMax` and `CPUQuota` on both daemons; capacity limits come from the backend | — |
| T9 | Malformed input crashes the daemon | Strict parser (unknown keys rejected). Unit tests, ASan and UBSan in CI. | Not fuzzed yet. Add a libFuzzer target for `parseConfig`. |

## Open items

- Define the Redfish privilege for switch writes. A separate
  `ConfigureSwitch` OEM privilege beats overloading `ConfigureComponents`.
- Provision the production HMAC key and decide its rotation story.
- Forward the audit log to a remote collector.
- Add a fuzz target for the configuration parser and the CMIS/SFF parsers.
