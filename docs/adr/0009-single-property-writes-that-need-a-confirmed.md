# ADR-0009: Single-property writes that need a confirmed commit are refused

**Status:** Accepted

## Context

Found during live D-Bus testing: a property write to an uplink LAG silently opened a 120 s confirm window. A Redfish PATCH client has no way to know it must confirm, so its change would revert minutes later.

## Decision

Property writes are one-object commits *only* when they need no confirmation. Otherwise the daemon refuses with `ConfirmRequired` and the client must use `Configuration.Apply` with an explicit confirm timeout. Validation errors take precedence over `ConfirmRequired`.

## Consequences

- No change ever reverts without the client having asked for a confirm window.
- Risky changes need a slightly heavier client flow, which is the point.
