# ADR-0002: One owner daemon: phosphor-switchd

**Status:** Accepted

## Context

OpenBMC convention is one daemon per D-Bus object tree. Several writers to the ASIC (network daemon, a Redfish handler, an IPMI OEM command) would race and none could guarantee validation or rollback.

## Decision

`phosphor-switchd` is the only process that writes switch configuration. bmcweb, IPMI and any other front end call its D-Bus API. It serializes all changes through one commit engine on one event loop.

## Consequences

- Validation, audit, rollback and persistence happen in exactly one place.
- The daemon is a single point of failure for *management* (not forwarding); systemd restarts it and it warm-reattaches.
- The D-Bus API is the product boundary; it is versioned through the YAML in `yaml/`.
