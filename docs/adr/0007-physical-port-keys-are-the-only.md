# ADR-0007: Physical port keys are the only identity crossing the backend line

**Status:** Accepted

## Context

Netdev names (swp1), SONiC names (Ethernet0) and SAI object IDs differ per backend and can change across reboots or breakout.

## Decision

Ports are identified by `<cage>/<subport>` (e.g. `cage12/1`), derived from the platform description and breakout. Each backend maps keys to its own names in its configuration (`backend.json`). D-Bus paths use `<cage>_<subport>`; cage names are restricted to `[A-Za-z][A-Za-z0-9]*` so the encoding is unambiguous.

## Consequences

- Configuration survives backend changes and ASIC re-enumeration.
- Breakout changes the set of keys; the planner handles recreated ports.
