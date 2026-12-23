// SPDX-License-Identifier: Apache-2.0
#include "switchcore/validator.hpp"

#include "switchcore/names.hpp"
#include "switchcore/registry.hpp"

#include <algorithm>
#include <format>
#include <set>

namespace switchcore
{

bool ValidationResult::ok() const
{
    return std::ranges::none_of(
        diagnostics,
        [](const auto& d) { return d.level == Diagnostic::Level::Error; });
}

std::vector<Diagnostic> ValidationResult::errors() const
{
    std::vector<Diagnostic> out;
    std::ranges::copy_if(diagnostics, std::back_inserter(out), [](auto& d)
                         { return d.level == Diagnostic::Level::Error; });
    return out;
}

std::vector<Diagnostic> ValidationResult::warnings() const
{
    std::vector<Diagnostic> out;
    std::ranges::copy_if(diagnostics, std::back_inserter(out), [](auto& d)
                         { return d.level == Diagnostic::Level::Warning; });
    return out;
}

namespace
{

class Checker
{
  public:
    Checker(const SwitchConfig& cand, const SwitchConfig& running,
            const PlatformDescription& platform, const Capabilities& caps,
            const ValidateOptions& opts)
        : cand(cand), running(running), platform(platform), caps(caps),
          opts(opts)
    {
        for (const auto& k : platform.portsFor(cand))
        {
            existing.insert(k);
        }
    }

    ValidationResult run()
    {
        checkBreakout();
        checkVlans();
        for (const auto& [key, cfg] : cand.ports)
        {
            checkPort(key, cfg);
        }
        checkLags();
        checkStp();
        checkSafety();
        return std::move(result);
    }

  private:
    void error(std::string_view id, std::string path, std::string message,
               std::vector<std::string> args = {})
    {
        result.diagnostics.push_back({Diagnostic::Level::Error, std::string(id),
                                      std::move(path), std::move(args),
                                      std::move(message)});
    }

    void warning(std::string_view id, std::string path, std::string message)
    {
        result.diagnostics.push_back({Diagnostic::Level::Warning,
                                      std::string(id),
                                      std::move(path),
                                      {},
                                      std::move(message)});
    }

    void requireFeature(std::string_view f, const std::string& path)
    {
        if (!caps.has(f))
        {
            error(msg::FeatureNotSupported, path,
                  std::format("Backend does not support {}", f),
                  {std::string(f)});
        }
    }

    void checkBreakout()
    {
        for (const auto& [cage, mode] : cand.breakout)
        {
            const std::string path = "breakout/" + cage;
            auto it = platform.cages.find(cage);
            if (it == platform.cages.end())
            {
                error(msg::UnknownCage, path,
                      std::format("Cage {} does not exist", cage), {cage});
                continue;
            }
            const auto& modes = it->second.breakoutModes;
            if (std::ranges::find(modes, mode) == modes.end())
            {
                error(msg::BreakoutModeNotSupported, path,
                      std::format("Cage {} does not support {}", cage, mode),
                      {cage, mode});
                continue;
            }
            if (!modes.empty() && mode != modes.front())
            {
                requireFeature(feature::Breakout, path);
            }
        }
    }

    void checkVlans()
    {
        if (cand.vlans.size() > caps.vlanCapacity)
        {
            error(msg::CapacityExceeded, "vlans",
                  std::format("{} VLANs exceed capacity {}", cand.vlans.size(),
                              caps.vlanCapacity));
        }
        for (const auto& [vid, cfg] : cand.vlans)
        {
            if (vid < kMinVlan || vid > kMaxVlan)
            {
                error(msg::InvalidVLANId, std::format("vlans/{}", vid),
                      std::format("VLAN ID {} is outside 1-4094", vid),
                      {std::to_string(vid)});
            }
        }
    }

    void requireVlan(uint16_t vid, const std::string& path)
    {
        if (!cand.vlans.contains(vid))
        {
            error(msg::VLANNotDefined, path,
                  std::format("VLAN {} is not defined on switch {}", vid,
                              platform.switchId),
                  {std::to_string(vid), platform.switchId});
        }
    }

    void checkL2(const L2Config& l2, const std::string& path)
    {
        if (l2.mode == VlanMode::Access)
        {
            if (l2.nativeVlan != 0 || !l2.allowed.empty())
            {
                error(msg::PropertyNotValidForMode, path,
                      "NativeVLAN and AllowedVLANs apply to Trunk mode only");
            }
            if (l2.accessVlan != 0)
            {
                requireVlan(l2.accessVlan, path);
            }
        }
        else
        {
            if (l2.accessVlan != 0)
            {
                error(msg::PropertyNotValidForMode, path,
                      "AccessVLAN applies to Access mode only");
            }
            if (l2.nativeVlan != 0)
            {
                requireVlan(l2.nativeVlan, path);
            }
            for (const auto& r : l2.allowed)
            {
                if (r.start < kMinVlan || r.end > kMaxVlan || r.start > r.end)
                {
                    error(msg::InvalidVLANRange, path,
                          std::format("Invalid VLAN range {}-{}", r.start,
                                      r.end));
                    continue;
                }
                // Report the first undefined VLAN per range, not thousands.
                for (uint32_t v = r.start; v <= r.end; ++v)
                {
                    if (!cand.vlans.contains(static_cast<uint16_t>(v)))
                    {
                        requireVlan(static_cast<uint16_t>(v), path);
                        break;
                    }
                }
            }
        }
        if (l2.storm)
        {
            requireFeature(feature::StormControl, path);
            for (const auto* rule :
                 {&l2.storm->broadcast, &l2.storm->unknownUnicast,
                  &l2.storm->multicast})
            {
                if (*rule && (*rule)->unit == RateUnit::Percent &&
                    (*rule)->rate > 100)
                {
                    error(msg::StormRateInvalid, path,
                          "Storm-control percentage must be 0-100");
                }
            }
        }
    }

    uint32_t effectiveSpeed(const std::string& key, const PortConfig& cfg)
    {
        if (cfg.speedMbps != 0)
        {
            return cfg.speedMbps;
        }
        auto pk = PortKey::parse(key);
        if (!pk)
        {
            return 0;
        }
        auto bm =
            BreakoutMode::parse(platform.effectiveBreakout(pk->cage, cand));
        return bm ? bm->speedMbps : 0;
    }

    void checkPort(const std::string& key, const PortConfig& cfg)
    {
        const std::string path = "ports/" + key;
        if (!existing.contains(key))
        {
            error(msg::UnknownPort, path,
                  std::format("Port {} does not exist in the current "
                              "breakout configuration",
                              key),
                  {key});
            return;
        }
        auto pk = PortKey::parse(key);
        const unsigned lanes = platform.lanesPerPort(pk->cage, cand);
        const auto bm =
            BreakoutMode::parse(platform.effectiveBreakout(pk->cage, cand));

        if (cfg.mtu < caps.minMtu || cfg.mtu > caps.maxMtu)
        {
            error(msg::MTUOutOfRange, path,
                  std::format("MTU {} outside {}-{}", cfg.mtu, caps.minMtu,
                              caps.maxMtu));
        }
        if (platform.managementVlan != 0 &&
            cfg.l2.carries(platform.managementVlan) && cfg.mtu < 1500)
        {
            error(msg::MTUOutOfRange, path,
                  "Ports carrying the management VLAN need MTU >= 1500");
        }

        if (cfg.speedMbps != 0)
        {
            requireFeature(feature::SpeedConfig, path);
            const bool divisible = lanes != 0 && cfg.speedMbps % lanes == 0;
            const uint32_t perLane = divisible ? cfg.speedMbps / lanes : 0;
            if (!divisible || !caps.perLaneSpeedsMbps.contains(perLane) ||
                (bm && cfg.speedMbps > bm->speedMbps))
            {
                error(msg::SpeedNotSupported, path,
                      std::format("{} Mb/s is not valid on {} lane(s)",
                                  cfg.speedMbps, lanes),
                      {std::to_string(cfg.speedMbps)});
            }
        }

        if (cfg.fec != Fec::Auto)
        {
            requireFeature(feature::FecConfig, path);
            if (cfg.fec == Fec::RS544)
            {
                requireFeature(feature::FecRS544, path);
            }
            const uint32_t speed = effectiveSpeed(key, cfg);
            const uint32_t perLane = lanes ? speed / lanes : 0;
            // 50G-per-lane PAM4 and above need RS-544 (IEEE 802.3 Cl. 91/134).
            if (perLane >= 50000 &&
                (cfg.fec == Fec::None || cfg.fec == Fec::RS528))
            {
                error(msg::FECIncompatible, path,
                      std::format("FEC {} is not valid for {} Mb/s per lane",
                                  toString(cfg.fec), perLane));
            }
        }
        if (cfg.autoneg)
        {
            requireFeature(feature::AutoNeg, path);
        }
        checkL2(cfg.l2, path);
    }

    void checkLags()
    {
        if (cand.lags.size() > caps.lagCapacity)
        {
            error(msg::CapacityExceeded, "lags",
                  std::format("{} LAGs exceed capacity {}", cand.lags.size(),
                              caps.lagCapacity));
        }
        std::map<std::string, std::string> owner;
        for (const auto& [name, lag] : cand.lags)
        {
            const std::string path = "lags/" + name;
            const bool nameOk =
                name.size() > 2 && name.starts_with("po") &&
                std::ranges::all_of(name.substr(2), [](char c)
                                    { return c >= '0' && c <= '9'; });
            if (!nameOk)
            {
                error(msg::InvalidLAGName, path,
                      "LAG names must be po<N>, e.g. po1");
            }
            if (lag.mode == LagMode::LACP)
            {
                requireFeature(feature::LagLacp, path);
            }
            if (lag.members.size() > caps.lagMemberCapacity)
            {
                error(msg::CapacityExceeded, path,
                      std::format("{} members exceed capacity {}",
                                  lag.members.size(), caps.lagMemberCapacity));
            }
            if (lag.minLinks == 0 ||
                (!lag.members.empty() && lag.minLinks > lag.members.size()))
            {
                error(msg::LAGMinLinksInvalid, path,
                      "MinLinks must be between 1 and the member count");
            }
            std::optional<uint32_t> speed;
            std::optional<uint16_t> mtu;
            for (const auto& m : lag.members)
            {
                if (!existing.contains(m))
                {
                    error(msg::UnknownPort, path,
                          std::format("Member {} does not exist", m), {m});
                    continue;
                }
                if (auto [it, inserted] = owner.emplace(m, name); !inserted)
                {
                    error(msg::LAGMemberConflict, path,
                          std::format("Port {} is already a member of {}", m,
                                      it->second),
                          {m, it->second});
                }
                const auto pcfg = cand.port(m);
                if (!pcfg.l2.isDefault())
                {
                    error(msg::LAGMemberHasL2Config, path,
                          std::format("Member {} has its own L2 configuration;"
                                      " configure the LAG instead",
                                      m),
                          {m});
                }
                const uint32_t s = effectiveSpeed(m, pcfg);
                if (speed && *speed != s)
                {
                    error(msg::LAGMemberSpeedMismatch, path,
                          std::format("Member {} runs at {} Mb/s, others at {}",
                                      m, s, *speed),
                          {m});
                }
                speed = s;
                if (mtu && *mtu != pcfg.mtu)
                {
                    error(msg::LAGMemberMTUMismatch, path,
                          std::format("Member {} has MTU {}, others {}", m,
                                      pcfg.mtu, *mtu),
                          {m});
                }
                mtu = pcfg.mtu;
            }
            checkL2(lag.l2, path);
        }
    }

    void checkStp()
    {
        switch (cand.stp.protocol)
        {
        case StpProtocol::None:
            break;
        case StpProtocol::STP:
            requireFeature(feature::StpStp, "stp");
            break;
        case StpProtocol::RSTP:
            requireFeature(feature::StpRstp, "stp");
            break;
        case StpProtocol::MSTP:
            requireFeature(feature::StpMstp, "stp");
            break;
        }
    }

    bool lagChangedFor(const std::string& port)
    {
        auto a = running.lagOf(port);
        auto b = cand.lagOf(port);
        if (a != b)
        {
            return true;
        }
        return a && running.lags.at(*a) != cand.lags.at(*a);
    }

    void checkSafety()
    {
        for (const auto& p : platform.protectedPorts)
        {
            if (running.port(p) != cand.port(p) || lagChangedFor(p))
            {
                result.touchesProtected = true;
                if (!opts.force)
                {
                    error(msg::ProtectedObjectChange, "ports/" + p,
                          std::format("Port {} is protected; changing it needs "
                                      "force and a confirmed commit",
                                      p),
                          {p});
                }
            }
        }
        if (platform.managementVlan != 0 &&
            running.vlans.contains(platform.managementVlan) &&
            !cand.vlans.contains(platform.managementVlan))
        {
            result.touchesProtected = true;
            if (!opts.force)
            {
                error(msg::ManagementVLANRemoval,
                      std::format("vlans/{}", platform.managementVlan),
                      "The management VLAN cannot be removed without force");
            }
        }
        for (const auto& p : platform.uplinkPorts)
        {
            if (running.port(p) != cand.port(p) || lagChangedFor(p))
            {
                result.touchesUplink = true;
            }
        }
        if (cand.breakout != running.breakout)
        {
            warning(msg::BreakoutRecreatesPorts, "breakout",
                    "Breakout change recreates ports; their traffic stops "
                    "until reconfigured");
        }
    }

    const SwitchConfig& cand;
    const SwitchConfig& running;
    const PlatformDescription& platform;
    const Capabilities& caps;
    const ValidateOptions& opts;
    std::set<std::string> existing;
    ValidationResult result;
};

} // namespace

ValidationResult validate(const SwitchConfig& candidate,
                          const SwitchConfig& running,
                          const PlatformDescription& platform,
                          const Capabilities& caps,
                          const ValidateOptions& options)
{
    return Checker(candidate, running, platform, caps, options).run();
}

} // namespace switchcore
