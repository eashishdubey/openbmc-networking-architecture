# ADR-0003: Backends behind a capability-reporting interface

**Status:** Accepted

## Context

Target switches span Linux switchdev, SONiC (SWSS/CONFIG_DB), SAI on a vendor SDK, and DENT. Their feature sets differ (e.g. switchdev cannot set FEC through generic netlink).

## Decision

`switchcore::Backend` is a small, whole-object, idempotent interface (`applyVlan`, `applyPort`, `applyLag`, ...). Each backend reports `Capabilities`; the validator rejects configuration the backend cannot honour *before* anything is applied. Unsupported methods return `NotSupported`, never a silent success. A conformance suite (`test/conformance`) runs against every backend.

## Consequences

- Adding a backend = implement the interface + pass the conformance suite; nothing above the line changes.
- Capabilities are runtime, so one image serves several boards.
- The interface must stay small; per-ASIC knobs belong in backend configuration, not in the core model.
