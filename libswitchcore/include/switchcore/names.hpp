// SPDX-License-Identifier: Apache-2.0
//
// Stable string names for enums. These strings are part of the persisted
// configuration format and of the D-Bus/Redfish surface: never rename one
// without a schema migration (docs/adr/0004).
#pragma once

#include "switchcore/types.hpp"

#include <array>
#include <optional>
#include <string_view>
#include <utility>

namespace switchcore
{

template <typename E>
struct EnumNames;

#define SWITCHCORE_ENUM_NAMES(E, N, ...)                                       \
    template <>                                                                \
    struct EnumNames<E>                                                        \
    {                                                                          \
        static constexpr std::array<std::pair<E, std::string_view>, N> values{ \
            {__VA_ARGS__}};                                                    \
    }

SWITCHCORE_ENUM_NAMES(AdminState, 2, {AdminState::Up, "Up"},
                      {AdminState::Down, "Down"});
SWITCHCORE_ENUM_NAMES(OperState, 5, {OperState::Up, "Up"},
                      {OperState::Down, "Down"},
                      {OperState::Testing, "Testing"},
                      {OperState::LowerLayerDown, "LowerLayerDown"},
                      {OperState::NotPresent, "NotPresent"});
SWITCHCORE_ENUM_NAMES(Fec, 4, {Fec::Auto, "Auto"}, {Fec::None, "None"},
                      {Fec::RS528, "RS528"}, {Fec::RS544, "RS544"});
SWITCHCORE_ENUM_NAMES(VlanMode, 2, {VlanMode::Access, "Access"},
                      {VlanMode::Trunk, "Trunk"});
SWITCHCORE_ENUM_NAMES(LagMode, 2, {LagMode::Static, "Static"},
                      {LagMode::LACP, "LACP"});
SWITCHCORE_ENUM_NAMES(LacpRate, 2, {LacpRate::Slow, "Slow"},
                      {LacpRate::Fast, "Fast"});
SWITCHCORE_ENUM_NAMES(StpProtocol, 4, {StpProtocol::None, "None"},
                      {StpProtocol::STP, "STP"}, {StpProtocol::RSTP, "RSTP"},
                      {StpProtocol::MSTP, "MSTP"});
SWITCHCORE_ENUM_NAMES(StpPortState, 6, {StpPortState::Disabled, "Disabled"},
                      {StpPortState::Blocking, "Blocking"},
                      {StpPortState::Listening, "Listening"},
                      {StpPortState::Learning, "Learning"},
                      {StpPortState::Forwarding, "Forwarding"},
                      {StpPortState::Discarding, "Discarding"});
SWITCHCORE_ENUM_NAMES(RateUnit, 3, {RateUnit::PPS, "PPS"},
                      {RateUnit::Kbps, "Kbps"},
                      {RateUnit::Percent, "Percent"});
SWITCHCORE_ENUM_NAMES(PortType, 5, {PortType::FrontPanel, "FrontPanel"},
                      {PortType::Internal, "Internal"},
                      {PortType::CPU, "CPU"},
                      {PortType::HostFacing, "HostFacing"},
                      {PortType::Uplink, "Uplink"});

#undef SWITCHCORE_ENUM_NAMES

template <typename E>
constexpr std::string_view toString(E value)
{
    for (const auto& [v, name] : EnumNames<E>::values)
    {
        if (v == value)
        {
            return name;
        }
    }
    return "Unknown";
}

template <typename E>
constexpr std::optional<E> fromString(std::string_view name)
{
    for (const auto& [v, n] : EnumNames<E>::values)
    {
        if (n == name)
        {
            return v;
        }
    }
    return std::nullopt;
}

} // namespace switchcore
