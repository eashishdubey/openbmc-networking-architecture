# ADR-0001: The BMC owns switch intent, observation and trust, never forwarding

**Status:** Accepted

## Context

A top-of-rack switch on the same board as the BMC needs one management authority. Putting the BMC in the data path (software forwarding, or the ASIC depending on BMC liveness) would make every BMC reboot, firmware update or hang a rack outage.

## Decision

The BMC holds the desired configuration, programs the switch through a backend, observes state and verifies the result. The ASIC (or switch CPU) forwards on its own and keeps forwarding while the BMC restarts. No BMC process sits in a packet path.

## Consequences

- BMC restart is a non-event for traffic; `warmReattach` + reconcile is mandatory for every backend (ADR-0003).
- The BMC must detect configuration it did not make (drift) because it cannot prevent the switch CPU from being changed underneath it.
- Features that need per-packet BMC involvement (e.g. software sFlow sampling) are out of scope.
