# switchdev backend

Drives any Linux switchdev driver (and veth/netdevsim in CI) through
rtnetlink and sysfs. No libnl dependency.

| Backend method | Status | Mechanism | Next step |
| --- | --- | --- | --- |
| `init` | Done | Create VLAN-aware bridge, enslave mapped netdevs | — |
| `warmReattach` | Partial | Verifies the bridge exists | Rebuild `appliedL2` from an `RTM_GETLINK` `AF_BRIDGE` dump with `RTEXT_FILTER_BRVLAN` |
| `applyPort` admin, MTU, VLANs | Done | `RTM_NEWLINK`, `IFLA_MTU`, `IFLA_AF_SPEC`/`IFLA_BRIDGE_VLAN_INFO` | — |
| `applyPort` speed, FEC, autoneg | Not started | — | ethtool netlink (`ETHTOOL_MSG_LINKMODES_SET`, `ETHTOOL_MSG_FEC_SET`) via generic netlink |
| `applyBreakout` | Not started | — | devlink `port split` / `unsplit` |
| `applyVlan` / `removeVlan` | Done | VLAN on bridge device (`self`) | Per-VLAN learning via `RTM_NEWVLAN` options |
| `applyLag` / `removeLag` | Done | bonding (802.3ad or balance-xor), `IFLA_MASTER` | Hash policy (`IFLA_BOND_XMIT_HASH_POLICY`) |
| `applyStp` | Partial | `IFLA_BR_STP_STATE`; mstpd takes over via `/sbin/bridge-stp` | Priority/timers through `mstpctl` |
| Storm control | Not started | — | tc `matchall` + `police`, offloaded by the driver |
| `observedConfig` | Partial | sysfs admin/MTU, shadow for L2 | Kernel dump (see warmReattach) |
| `portState` | Done | sysfs `operstate`, `speed`, bonding slave LACP state | — |
| `counters` | Done | sysfs `statistics/*` | Driver-specific `ethtool -S` stats for FEC counters |
| `fdb` / `fdbFlush` | Not started | — | `RTM_GETNEIGH` / `RTM_DELNEIGH` with `AF_BRIDGE` |
| `subscribe` | Not started | — | `RTNLGRP_LINK` multicast group |

`capabilities()` reports only the Done features, so validation refuses
configuration this backend cannot apply. Update both together.

## Testing

`ci/netdevsim.sh` creates a network namespace with veth pairs mapped as
switch ports and runs `conformance-switchdev` inside it (needs root or
CAP_NET_ADMIN).
