# SAI backend (skeleton, disabled by default)

Direct SAI integration for the **BMC-direct** deployment, where the BMC (or a
switch CPU running only this daemon) links the vendor SAI library and owns
orchestration that SONiC's `orchagent` would otherwise perform.

Enable with `-Dbackend-sai=enabled` once vendor headers and the library are
available as a pkg-config package named `sai`.

## Method → SAI mapping

| Backend method | SAI calls |
| --- | --- |
| `init` | `sai_api_initialize`, `sai_api_query` for SWITCH/PORT/VLAN/LAG/FDB/BRIDGE/HOSTIF, `create_switch` with `SAI_SWITCH_ATTR_INIT_SWITCH=true` and the notification callbacks |
| `warmReattach` | `create_switch` with `SAI_SWITCH_ATTR_INIT_SWITCH=false` / vendor warm-boot profile, then rebuild port key ↔ `sai_object_id_t` map from `SAI_SWITCH_ATTR_PORT_LIST` and lane lists |
| `applyBreakout` | `remove_port` for old ports, `create_port` with `SAI_PORT_ATTR_HW_LANE_LIST` and `SAI_PORT_ATTR_SPEED` per new port |
| `applyPort` | `set_port_attribute`: `ADMIN_STATE`, `SPEED`, `FEC_MODE`, `AUTO_NEG_MODE`, `MTU`, `PORT_VLAN_ID`; bridge port via `create_bridge_port` |
| `applyVlan` / `removeVlan` | `create_vlan` (`SAI_VLAN_ATTR_VLAN_ID`, `LEARN_DISABLE`), `remove_vlan` |
| VLAN membership | `create_vlan_member` / `remove_vlan_member` with `SAI_VLAN_MEMBER_ATTR_VLAN_TAGGING_MODE`; use bulk APIs for large trunks |
| `applyLag` | `create_lag`, `create_lag_member` / `remove_lag_member`; LACP runs in teamd on host interfaces (`create_hostif` per port) |
| `applyStp` | `create_stp`, `set_stp_port_attribute` driven by mstpd state on host interfaces |
| Storm control | `create_policer` + `SAI_PORT_ATTR_BROADCAST_STORM_CONTROL_POLICER_ID` (and unknown unicast / multicast) |
| `counters` | `get_port_stats` (`SAI_PORT_STAT_IF_IN_OCTETS`, ..., `SAI_PORT_STAT_IF_IN_FEC_CORRECTABLE_FRAMES`) |
| `fdb` / `fdbFlush` | `get_switch_attribute` FDB dump where supported, `flush_fdb_entries` |
| Events | `SAI_SWITCH_ATTR_PORT_STATE_CHANGE_NOTIFY`, `SWITCH_SHUTDOWN_REQUEST_NOTIFY` |

## Budget warning

Vendor SAI libraries are often the largest memory consumer in the system.
Measure RSS on target hardware before choosing BMC-direct (book chapter 18,
docs/adr/0008).
