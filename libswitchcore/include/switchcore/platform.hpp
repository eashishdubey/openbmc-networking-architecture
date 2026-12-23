// SPDX-License-Identifier: Apache-2.0
//
// What the hardware is (cages, lanes, protected objects) and what the
// backend can do (capabilities). Neither is user configuration: the
// platform comes from the machine layer (platform.json), the capabilities
// come from the backend at runtime (ADR-0003).
#pragma once

#include "switchcore/types.hpp"

#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace switchcore
{

struct CageInfo
{
    PortType type = PortType::FrontPanel;
    uint8_t lanes = 4;
    /// Supported breakout modes; the first one is the default.
    std::vector<std::string> breakoutModes;
};

struct PlatformDescription
{
    std::string switchId = "tor0";
    std::map<std::string, CageInfo> cages;
    /// Ports whose change needs `force` and a confirmed commit (ADR-0005).
    std::set<std::string> protectedPorts;
    /// Ports whose change needs a confirmed commit.
    std::set<std::string> uplinkPorts;
    /// VLAN that carries management traffic; 0 = none. Cannot be removed.
    uint16_t managementVlan = 0;

    /// Breakout mode in effect for a cage under `cfg`.
    std::string effectiveBreakout(const std::string& cage,
                                  const SwitchConfig& cfg) const;
    /// All logical port keys that exist under `cfg`, sorted.
    std::vector<std::string> portsFor(const SwitchConfig& cfg) const;
    /// Number of SerDes lanes behind one logical port of this cage.
    unsigned lanesPerPort(const std::string& cage,
                          const SwitchConfig& cfg) const;
};

/// Feature flags a backend can report. Validation refuses configuration the
/// backend cannot honour instead of failing at apply time.
namespace feature
{
inline constexpr std::string_view SpeedConfig = "Port.SpeedConfig";
inline constexpr std::string_view FecConfig = "Port.FecConfig";
inline constexpr std::string_view AutoNeg = "Port.AutoNeg";
inline constexpr std::string_view Breakout = "Breakout.Config";
inline constexpr std::string_view FecRS544 = "FEC.RS544";
inline constexpr std::string_view LagLacp = "LAG.LACP";
inline constexpr std::string_view StpStp = "STP.STP";
inline constexpr std::string_view StpRstp = "STP.RSTP";
inline constexpr std::string_view StpMstp = "STP.MSTP";
inline constexpr std::string_view StormControl = "StormControl";
inline constexpr std::string_view FdbQuery = "FDB.Query";
} // namespace feature

struct Capabilities
{
    std::set<std::string, std::less<>> features;
    uint32_t vlanCapacity = 4094;
    uint32_t lagCapacity = 64;
    uint32_t lagMemberCapacity = 8;
    uint32_t fdbCapacity = 32768;
    uint16_t minMtu = 1280;
    uint16_t maxMtu = 9216;
    /// Per-lane speeds the SerDes supports, e.g. {25000, 50000, 100000}.
    std::set<uint32_t> perLaneSpeedsMbps;

    bool has(std::string_view f) const
    {
        return features.contains(f);
    }
};

} // namespace switchcore
