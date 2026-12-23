# ADR-0008: Transceiver management is a separate daemon

**Status:** Accepted

## Context

Optics live on slow, shared, mux'd I2C buses. A hung module can stall an I2C transaction for seconds; 64 cages of DOM polling is a bandwidth problem.

## Decision

`phosphor-transceiverd` owns module presence, identity, DOM and thresholds, with a budgeted poll scheduler that prioritises presence and alarms and isolates repeatedly failing modules. It never blocks `phosphor-switchd`; the two meet only on D-Bus inventory.

## Consequences

- A bad module cannot delay a configuration commit.
- Module temperature is a standard `Sensor.Value`, so existing thermal policy works unchanged.
