// SPDX-License-Identifier: Apache-2.0
//
// Core value types for the switch configuration model.
//
// This header is deliberately free of D-Bus, Redfish and vendor types
// (ADR-0010): everything above the backend line speaks these types, and
// everything below it translates them.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace switchcore
{

enum class AdminState
{
    Up,
    Down,
};

enum class OperState
{
    Up,
    Down,
    Testing,
    LowerLayerDown,
    NotPresent,
};

enum class Fec
{
    Auto,
    None,
    RS528,
    RS544,
};

enum class VlanMode
{
    Access,
    Trunk,
};

enum class LagMode
{
    Static,
    LACP,
};

enum class LacpRate
{
    Slow,
    Fast,
};

enum class StpProtocol
{
    None,
    STP,
    RSTP,
    MSTP,
};

enum class StpPortState
{
    Disabled,
    Blocking,
    Listening,
    Learning,
    Forwarding,
    Discarding,
};

enum class RateUnit
{
    PPS,
    Kbps,
    Percent,
};

enum class PortType
{
    FrontPanel,
    Internal,
    CPU,
    HostFacing,
    Uplink,
};

inline constexpr uint16_t kMinVlan = 1;
inline constexpr uint16_t kMaxVlan = 4094;

struct VlanRange
{
    uint16_t start = 0;
    uint16_t end = 0;

    bool contains(uint16_t vid) const
    {
        return vid >= start && vid <= end;
    }
    bool operator==(const VlanRange&) const = default;
};

struct StormRule
{
    RateUnit unit = RateUnit::PPS;
    uint32_t rate = 0;
    bool operator==(const StormRule&) const = default;
};

struct StormControl
{
    std::optional<StormRule> broadcast;
    std::optional<StormRule> unknownUnicast;
    std::optional<StormRule> multicast;
    bool operator==(const StormControl&) const = default;
};

/// L2 configuration shared by physical ports and LAGs.
/// The port side is the source of truth for VLAN membership (ADR-0006).
struct L2Config
{
    VlanMode mode = VlanMode::Access;
    uint16_t accessVlan = 0;        ///< Access only; 0 = no VLAN
    uint16_t nativeVlan = 0;        ///< Trunk only; 0 = no untagged VLAN
    std::vector<VlanRange> allowed; ///< Trunk only
    bool stpEdge = false;
    bool bpduGuard = false;
    std::optional<StormControl> storm;

    bool isDefault() const
    {
        return *this == L2Config{};
    }
    /// True if the VLAN is carried by this port (tagged or untagged).
    bool carries(uint16_t vid) const;
    bool operator==(const L2Config&) const = default;
};

struct PortConfig
{
    AdminState admin = AdminState::Down;
    uint32_t speedMbps = 0; ///< 0 = platform default for the breakout mode
    Fec fec = Fec::Auto;
    bool autoneg = false;
    uint16_t mtu = 9100;
    std::string description;
    L2Config l2;

    bool operator==(const PortConfig&) const = default;
};

struct VlanConfig
{
    std::string name;
    bool learning = true;
    bool operator==(const VlanConfig&) const = default;
};

struct LagConfig
{
    LagMode mode = LagMode::LACP;
    LacpRate rate = LacpRate::Slow;
    AdminState admin = AdminState::Up;
    uint8_t minLinks = 1;
    std::vector<std::string> members; ///< port keys, e.g. "cage1/1"
    L2Config l2;
    bool operator==(const LagConfig&) const = default;
};

struct StpConfig
{
    StpProtocol protocol = StpProtocol::RSTP;
    uint16_t bridgePriority = 32768;
    uint8_t helloTime = 2;
    uint8_t forwardDelay = 15;
    uint8_t maxAge = 20;
    bool operator==(const StpConfig&) const = default;
};

/// The whole desired configuration of one switch. It is the unit of
/// validation, commit, persistence, diff and rollback (ADR-0004).
///
/// A port that is absent from `ports` has the default PortConfig.
struct SwitchConfig
{
    static constexpr uint32_t kSchemaVersion = 1;

    uint32_t schemaVersion = kSchemaVersion;
    uint64_t generation = 0;
    std::map<std::string, std::string> breakout; ///< cage -> "4x100G"
    std::map<std::string, PortConfig> ports;     ///< "cage12/1" -> config
    std::map<uint16_t, VlanConfig> vlans;
    std::map<std::string, LagConfig> lags; ///< "po1" -> config
    StpConfig stp;

    /// Effective configuration of a port (default if absent).
    PortConfig port(const std::string& key) const;
    /// Name of the LAG that has this port as a member, if any.
    std::optional<std::string> lagOf(const std::string& portKey) const;

    bool operator==(const SwitchConfig&) const = default;
};

/// Physical identity of a logical port: the cage plus a 1-based sub-port.
struct PortKey
{
    std::string cage;
    unsigned subport = 1;

    std::string str() const;
    static std::optional<PortKey> parse(std::string_view key);
};

/// A breakout mode such as "4x100G": `count` logical ports, each with a
/// maximum speed of `speedMbps`.
struct BreakoutMode
{
    unsigned count = 1;
    uint32_t speedMbps = 0;

    static std::optional<BreakoutMode> parse(std::string_view mode);
};

} // namespace switchcore
