// SPDX-License-Identifier: Apache-2.0
#include "switchbe/switchdev_backend.hpp"

#include "switchcore/registry.hpp"

#include <format>
#include <fstream>
#include <net/if.h>
#include <set>

namespace switchbe
{

using namespace switchcore;

namespace
{

Status notSupported(std::string what)
{
    return fail(std::string(msg::NotSupported),
                "switchdev backend: " + std::move(what) + " not implemented");
}

/// VLAN membership of an L2 config as {vid -> untagged}.
std::map<uint16_t, bool> membership(const L2Config& l2)
{
    std::map<uint16_t, bool> m;
    if (l2.mode == VlanMode::Access)
    {
        if (l2.accessVlan != 0)
        {
            m[l2.accessVlan] = true;
        }
        return m;
    }
    for (const auto& r : l2.allowed)
    {
        for (uint32_t v = r.start; v <= r.end; ++v)
        {
            m[static_cast<uint16_t>(v)] = false;
        }
    }
    if (l2.nativeVlan != 0)
    {
        m[l2.nativeVlan] = true;
    }
    return m;
}

} // namespace

SwitchdevBackend::SwitchdevBackend(SwitchdevOptions options)
    : options(std::move(options)), sock(std::make_unique<nl::Socket>())
{
}

SwitchdevBackend::~SwitchdevBackend() = default;

Capabilities SwitchdevBackend::capabilities() const
{
    // Only what this implementation really does. Speed/FEC (ethtool
    // netlink), breakout (devlink port split), storm control (tc police) and
    // FDB dump are on the roadmap: see README.md in this directory.
    Capabilities c;
    c.features = {std::string(feature::LagLacp), std::string(feature::StpStp),
                  std::string(feature::StpRstp)};
    c.vlanCapacity = 4094;
    c.lagCapacity = 32;
    c.lagMemberCapacity = 16;
    c.maxMtu = 9216;
    return c;
}

Result<std::string> SwitchdevBackend::netdevOf(const std::string& key) const
{
    auto it = options.netdevs.find(key);
    if (it == options.netdevs.end())
    {
        return fail(std::string(msg::UnknownPort),
                    "no netdev mapped for port " + key);
    }
    return it->second;
}

Result<int> SwitchdevBackend::ifindexOf(const std::string& netdev) const
{
    const unsigned idx = ::if_nametoindex(netdev.c_str());
    if (idx == 0)
    {
        return fail(std::string(msg::BackendApplyFailed),
                    "netdev " + netdev + " not found");
    }
    return static_cast<int>(idx);
}

std::optional<std::string>
SwitchdevBackend::readSysfs(const std::string& netdev,
                            const std::string& attr) const
{
    std::ifstream in(options.sysfsNet / netdev / attr);
    std::string value;
    if (!in || !std::getline(in, value))
    {
        return std::nullopt;
    }
    return value;
}

Status SwitchdevBackend::init(const PlatformDescription&)
{
    if (options.createBridge && ::if_nametoindex(options.bridge.c_str()) == 0)
    {
        if (auto s = nl::createBridge(*sock, options.bridge, true); !s)
        {
            return s;
        }
    }
    auto br = ifindexOf(options.bridge);
    if (!br)
    {
        return std::unexpected(br.error());
    }
    if (auto s = nl::setLinkUp(*sock, *br, true); !s)
    {
        return s;
    }
    for (const auto& [key, dev] : options.netdevs)
    {
        auto idx = ifindexOf(dev);
        if (!idx)
        {
            return std::unexpected(idx.error());
        }
        if (auto s = nl::setMaster(*sock, *idx, *br); !s)
        {
            return s;
        }
        // Start with no VLANs: the bridge adds default PVID 1 on enslave.
        (void)nl::bridgeVlan(*sock, *idx, 1, 1, false, false, false);
    }
    return ok();
}

Status SwitchdevBackend::warmReattach()
{
    // Netdevs, bridge and bonds survive a BMC daemon restart, so reattach is
    // just verifying they exist. VLAN state recovery is a TODO (header).
    if (ifindexOf(options.bridge))
    {
        return ok();
    }
    return fail(std::string(msg::NotSupported), "bridge missing: cold start");
}

Status SwitchdevBackend::applyBreakout(const std::string&, const std::string&)
{
    return notSupported("breakout (devlink port split)");
}

Status SwitchdevBackend::applyVlan(uint16_t vid, const VlanConfig& cfg)
{
    // A VLAN exists on a Linux bridge through its members; we add it to the
    // bridge device itself ("self") so the CPU can join it if needed.
    auto br = ifindexOf(options.bridge);
    if (!br)
    {
        return std::unexpected(br.error());
    }
    shadow.vlans[vid] = cfg;
    return nl::bridgeVlan(*sock, *br, vid, vid, false, false, true, true);
    // TODO: per-VLAN learning toggle needs the bridge VLAN options API
    // (RTM_NEWVLAN, kernel >= 5.15) or per-port learning.
}

Status SwitchdevBackend::removeVlan(uint16_t vid)
{
    auto br = ifindexOf(options.bridge);
    if (!br)
    {
        return std::unexpected(br.error());
    }
    shadow.vlans.erase(vid);
    return nl::bridgeVlan(*sock, *br, vid, vid, false, false, false, true);
}

Status SwitchdevBackend::applyL2(const std::string& netdev,
                                 const L2Config& oldL2, const L2Config& newL2)
{
    auto idx = ifindexOf(netdev);
    if (!idx)
    {
        return std::unexpected(idx.error());
    }
    const auto before = membership(oldL2);
    const auto after = membership(newL2);
    for (const auto& [vid, untagged] : before)
    {
        if (!after.contains(vid))
        {
            if (auto s =
                    nl::bridgeVlan(*sock, *idx, vid, vid, false, false, false);
                !s)
            {
                return s;
            }
        }
    }
    for (const auto& [vid, untagged] : after)
    {
        auto it = before.find(vid);
        if (it != before.end() && it->second == untagged)
        {
            continue;
        }
        if (auto s =
                nl::bridgeVlan(*sock, *idx, vid, vid, untagged, untagged, true);
            !s)
        {
            return s;
        }
    }
    if (newL2.storm)
    {
        return notSupported("storm control");
    }
    appliedL2[netdev] = newL2;
    return ok();
}

Status SwitchdevBackend::applyPort(const std::string& key,
                                   const PortConfig& cfg)
{
    if (cfg.speedMbps != 0 || cfg.fec != Fec::Auto || cfg.autoneg)
    {
        return notSupported("speed/FEC/autoneg (ethtool netlink)");
    }
    auto dev = netdevOf(key);
    if (!dev)
    {
        return std::unexpected(dev.error());
    }
    auto idx = ifindexOf(*dev);
    if (!idx)
    {
        return std::unexpected(idx.error());
    }
    if (auto s = nl::setMtu(*sock, *idx, cfg.mtu); !s)
    {
        return s;
    }
    if (auto s = applyL2(*dev, appliedL2[*dev], cfg.l2); !s)
    {
        return s;
    }
    if (auto s = nl::setLinkUp(*sock, *idx, cfg.admin == AdminState::Up); !s)
    {
        return s;
    }
    shadow.ports[key] = cfg;
    return ok();
}

Status SwitchdevBackend::applyLag(const std::string& name, const LagConfig& cfg)
{
    // Bonds cannot change mode with members attached; recreate on change.
    auto existing = appliedLags.find(name);
    const bool recreate =
        existing != appliedLags.end() && (existing->second.mode != cfg.mode ||
                                          existing->second.rate != cfg.rate);
    if (recreate)
    {
        if (auto s = removeLag(name); !s)
        {
            return s;
        }
    }
    if (::if_nametoindex(name.c_str()) == 0)
    {
        if (auto s = nl::createBond(*sock, name, cfg.mode == LagMode::LACP,
                                    cfg.rate == LacpRate::Fast, cfg.minLinks);
            !s)
        {
            return s;
        }
    }
    auto bond = ifindexOf(name);
    auto br = ifindexOf(options.bridge);
    if (!bond || !br)
    {
        return fail(std::string(msg::BackendApplyFailed),
                    "bond or bridge missing");
    }
    // The kernel forces the bond's MTU onto every member it enslaves (and
    // restores the member's own MTU on release). The validator guarantees
    // members agree, so give the bond their MTU first; otherwise members
    // silently drop to the bond default of 1500. Found on netdevsim in CI.
    if (!cfg.members.empty())
    {
        if (auto s =
                nl::setMtu(*sock, *bond, shadow.port(cfg.members.front()).mtu);
            !s)
        {
            return s;
        }
    }
    const std::set<std::string> wanted(cfg.members.begin(), cfg.members.end());
    std::set<std::string> had;
    if (auto it = appliedLags.find(name); it != appliedLags.end())
    {
        had.insert(it->second.members.begin(), it->second.members.end());
    }
    for (const auto& m : had)
    {
        if (!wanted.contains(m))
        {
            auto dev = netdevOf(m);
            auto idx = dev ? ifindexOf(*dev) : Result<int>(0);
            if (idx && *idx > 0)
            {
                (void)nl::setMaster(*sock, *idx, *br); // back to the bridge
            }
        }
    }
    for (const auto& m : wanted)
    {
        auto dev = netdevOf(m);
        if (!dev)
        {
            return std::unexpected(dev.error());
        }
        auto idx = ifindexOf(*dev);
        if (!idx)
        {
            return std::unexpected(idx.error());
        }
        // A link must be down to be enslaved to a bond.
        (void)nl::setLinkUp(*sock, *idx, false);
        if (auto s = nl::setMaster(*sock, *idx, *bond); !s)
        {
            return s;
        }
        // Enslaving opens the port; restore its configured admin state. A
        // member that is admin down stays in the bond but carries nothing,
        // as on a hardware switch.
        if (auto s = nl::setLinkUp(*sock, *idx,
                                   shadow.port(m).admin == AdminState::Up);
            !s)
        {
            return s;
        }
    }
    if (auto s = nl::setMaster(*sock, *bond, *br); !s)
    {
        return s;
    }
    if (auto s = applyL2(name, appliedL2[name], cfg.l2); !s)
    {
        return s;
    }
    if (auto s = nl::setLinkUp(*sock, *bond, cfg.admin == AdminState::Up); !s)
    {
        return s;
    }
    appliedLags[name] = cfg;
    shadow.lags[name] = cfg;
    return ok();
}

Status SwitchdevBackend::removeLag(const std::string& name)
{
    auto bond = ifindexOf(name);
    if (!bond)
    {
        return std::unexpected(bond.error());
    }
    if (auto s = nl::deleteLink(*sock, *bond); !s)
    {
        return s;
    }
    // Deleting the bond releases members; put them back on the bridge.
    if (auto it = appliedLags.find(name); it != appliedLags.end())
    {
        auto br = ifindexOf(options.bridge);
        for (const auto& m : it->second.members)
        {
            auto dev = netdevOf(m);
            auto idx = dev ? ifindexOf(*dev) : Result<int>(0);
            if (br && idx && *idx > 0)
            {
                (void)nl::setMaster(*sock, *idx, *br);
            }
        }
    }
    appliedLags.erase(name);
    appliedL2.erase(name);
    shadow.lags.erase(name);
    return ok();
}

Status SwitchdevBackend::applyStp(const StpConfig& cfg)
{
    if (cfg.protocol == StpProtocol::MSTP)
    {
        return notSupported("MSTP");
    }
    auto br = ifindexOf(options.bridge);
    if (!br)
    {
        return std::unexpected(br.error());
    }
    // TODO: push priority/timers to mstpd via mstpctl once it owns the bridge.
    shadow.stp = cfg;
    return nl::setBridgeStp(*sock, *br, cfg.protocol != StpProtocol::None);
}

Result<SwitchConfig> SwitchdevBackend::observedConfig()
{
    // Partial observation: admin state and MTU come from the kernel; L2 and
    // LAG state come from the shadow until the RTM_GETLINK dump lands.
    SwitchConfig cfg = shadow;
    for (const auto& [key, dev] : options.netdevs)
    {
        auto flags = readSysfs(dev, "flags");
        auto mtu = readSysfs(dev, "mtu");
        if (!flags || !mtu)
        {
            continue;
        }
        PortConfig pc = shadow.port(key);
        pc.admin = (std::stoul(*flags, nullptr, 16) & IFF_UP)
                       ? AdminState::Up
                       : AdminState::Down;
        pc.mtu = static_cast<uint16_t>(std::stoul(*mtu));
        if (pc == PortConfig{})
        {
            cfg.ports.erase(key);
        }
        else
        {
            cfg.ports[key] = pc;
        }
    }
    return cfg;
}

Result<PortState> SwitchdevBackend::portState(const std::string& key)
{
    auto dev = netdevOf(key);
    if (!dev)
    {
        return std::unexpected(dev.error());
    }
    PortState st;
    auto oper = readSysfs(*dev, "operstate");
    if (!oper)
    {
        st.oper = OperState::NotPresent;
        return st;
    }
    st.oper = *oper == "up"               ? OperState::Up
              : *oper == "testing"        ? OperState::Testing
              : *oper == "lowerlayerdown" ? OperState::LowerLayerDown
                                          : OperState::Down;
    if (auto speed = readSysfs(*dev, "speed"))
    {
        try
        {
            const long s = std::stol(*speed);
            st.negotiatedSpeedMbps = s > 0 ? static_cast<uint32_t>(s) : 0;
        }
        catch (const std::exception&)
        {
        }
    }
    // Bonding exposes per-slave LACP state under bonding_slave/.
    if (auto ad = readSysfs(*dev, "bonding_slave/ad_actor_oper_port_state"))
    {
        const auto bits = std::stoul(*ad);
        st.lagCollecting = (bits & 0x10) != 0; // LACP "Collecting" bit
    }
    return st;
}

Result<CounterSnapshot> SwitchdevBackend::counters(const std::string& key)
{
    auto dev = netdevOf(key);
    if (!dev)
    {
        return std::unexpected(dev.error());
    }
    static const std::map<std::string, std::string> names{
        {"rx_bytes", "InOctets"},       {"rx_packets", "InPkts"},
        {"rx_errors", "InErrors"},      {"rx_dropped", "InDiscards"},
        {"rx_crc_errors", "FCSErrors"}, {"tx_bytes", "OutOctets"},
        {"tx_packets", "OutPkts"},      {"tx_errors", "OutErrors"},
        {"tx_dropped", "OutDiscards"},
    };
    CounterSnapshot snap;
    snap.collectedAtUs = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
    for (const auto& [file, name] : names)
    {
        if (auto v = readSysfs(*dev, "statistics/" + file))
        {
            snap.values[name] = std::stoull(*v);
        }
    }
    return snap;
}

Result<std::vector<FdbEntry>> SwitchdevBackend::fdb(const FdbFilter&, uint32_t,
                                                    uint32_t)
{
    return std::unexpected(
        notSupported("FDB dump (RTM_GETNEIGH AF_BRIDGE)").error());
}

Status SwitchdevBackend::fdbFlush(const FdbFilter&)
{
    return notSupported("FDB flush");
}

void SwitchdevBackend::subscribe(std::function<void(const BackendEvent&)> cb)
{
    // TODO: RTNLGRP_LINK multicast subscription for link up/down events.
    callback = std::move(cb);
}

} // namespace switchbe
