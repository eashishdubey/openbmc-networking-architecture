// SPDX-License-Identifier: Apache-2.0
// Shared fixtures. Keep the platform small: four 4-lane cages is enough to
// exercise breakout, LAGs, protected and uplink ports.
#pragma once

#include "switchcore/platform.hpp"
#include "switchcore/types.hpp"

namespace testutil
{

inline switchcore::PlatformDescription smallPlatform()
{
    using namespace switchcore;
    PlatformDescription p;
    p.switchId = "tor0";
    p.managementVlan = 4000;
    for (const char* c : {"cage1", "cage2", "cage3"})
    {
        p.cages[c] = CageInfo{PortType::FrontPanel, 4, {"1x100G", "4x25G"}};
    }
    p.cages["cage4"] = CageInfo{PortType::Internal, 1, {"1x10G"}};
    p.protectedPorts = {"cage4/1"};
    p.uplinkPorts = {"cage3/1"};
    return p;
}

/// Management VLAN plus the protected BMC port: what factory default does.
inline switchcore::SwitchConfig baseConfig()
{
    using namespace switchcore;
    SwitchConfig c;
    c.vlans[4000] = VlanConfig{"mgmt", true};
    PortConfig mgmt;
    mgmt.admin = AdminState::Up;
    mgmt.mtu = 1500;
    mgmt.l2.mode = VlanMode::Access;
    mgmt.l2.accessVlan = 4000;
    c.ports["cage4/1"] = mgmt;
    return c;
}

inline switchcore::PortConfig accessPort(uint16_t vid)
{
    switchcore::PortConfig p;
    p.admin = switchcore::AdminState::Up;
    p.l2.mode = switchcore::VlanMode::Access;
    p.l2.accessVlan = vid;
    return p;
}

} // namespace testutil
