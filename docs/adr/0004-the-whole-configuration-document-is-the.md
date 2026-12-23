# ADR-0004: The whole configuration document is the unit of change, stored as signed generations

**Status:** Accepted

## Context

Per-property imperative writes cannot be validated as a whole (a VLAN referenced by a port that a concurrent write deletes), cannot be rolled back atomically, and make drift detection ambiguous.

## Decision

Every change, including a single property write, produces a complete candidate `SwitchConfig` that is validated, planned (diff), applied, and persisted as generation N+1. Generations are written atomically (temp + fsync + rename + dir fsync) with an HMAC-SHA256 tag; corrupt or tampered generations are skipped and reported (`ConfigurationCorrupt`). Rollback commits an old generation's content as a new generation. A port absent from the document is a port in its default state.

## Consequences

- Rollback, audit (`from -> to` generation), Redfish ETags and drift detection all fall out of one mechanism.
- Storage cost is a few KiB per generation; the store keeps the last 10.
- The HMAC key must come from the platform root of trust; the NullSigner is development-only and logs a warning.
