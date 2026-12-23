// SPDX-License-Identifier: Apache-2.0
#include "switchcore/platform.hpp"
#include "switchcore/types.hpp"

#include <algorithm>
#include <charconv>

namespace switchcore
{

namespace
{

std::optional<unsigned> toUnsigned(std::string_view s)
{
    unsigned value = 0;
    const auto* end = s.data() + s.size();
    auto [ptr, ec] = std::from_chars(s.data(), end, value);
    if (ec != std::errc{} || ptr != end || s.empty())
    {
        return std::nullopt;
    }
    return value;
}

} // namespace

bool L2Config::carries(uint16_t vid) const
{
    if (mode == VlanMode::Access)
    {
        return accessVlan != 0 && accessVlan == vid;
    }
    if (nativeVlan == vid)
    {
        return true;
    }
    return std::ranges::any_of(allowed,
                               [vid](const auto& r) { return r.contains(vid); });
}

PortConfig SwitchConfig::port(const std::string& key) const
{
    auto it = ports.find(key);
    return it == ports.end() ? PortConfig{} : it->second;
}

std::optional<std::string> SwitchConfig::lagOf(const std::string& portKey) const
{
    for (const auto& [name, lag] : lags)
    {
        if (std::ranges::find(lag.members, portKey) != lag.members.end())
        {
            return name;
        }
    }
    return std::nullopt;
}

std::string PortKey::str() const
{
    return cage + "/" + std::to_string(subport);
}

std::optional<PortKey> PortKey::parse(std::string_view key)
{
    auto slash = key.rfind('/');
    // Exactly one '/', non-empty cage: "cage1/1/1" must not parse as cage
    // "cage1/1".
    if (slash == std::string_view::npos || slash == 0 ||
        key.find('/') != slash)
    {
        return std::nullopt;
    }
    auto sub = toUnsigned(key.substr(slash + 1));
    if (!sub || *sub == 0)
    {
        return std::nullopt;
    }
    return PortKey{std::string(key.substr(0, slash)), *sub};
}

std::optional<BreakoutMode> BreakoutMode::parse(std::string_view mode)
{
    // "<count>x<speed>G", e.g. "4x100G", "1x400G", "8x50G".
    auto x = mode.find('x');
    if (x == std::string_view::npos || mode.empty() || mode.back() != 'G')
    {
        return std::nullopt;
    }
    auto count = toUnsigned(mode.substr(0, x));
    auto gbps = toUnsigned(mode.substr(x + 1, mode.size() - x - 2));
    if (!count || !gbps || *count == 0 || *gbps == 0)
    {
        return std::nullopt;
    }
    return BreakoutMode{*count, *gbps * 1000U};
}

std::string PlatformDescription::effectiveBreakout(const std::string& cage,
                                                   const SwitchConfig& cfg) const
{
    if (auto it = cfg.breakout.find(cage); it != cfg.breakout.end())
    {
        return it->second;
    }
    auto c = cages.find(cage);
    if (c == cages.end() || c->second.breakoutModes.empty())
    {
        return "1x0G";
    }
    return c->second.breakoutModes.front();
}

std::vector<std::string> PlatformDescription::portsFor(
    const SwitchConfig& cfg) const
{
    std::vector<std::string> keys;
    for (const auto& [cage, info] : cages)
    {
        unsigned count = 1;
        if (auto bm = BreakoutMode::parse(effectiveBreakout(cage, cfg)))
        {
            count = bm->count;
        }
        for (unsigned i = 1; i <= count; ++i)
        {
            keys.push_back(PortKey{cage, i}.str());
        }
    }
    std::ranges::sort(keys);
    return keys;
}

unsigned PlatformDescription::lanesPerPort(const std::string& cage,
                                           const SwitchConfig& cfg) const
{
    auto c = cages.find(cage);
    if (c == cages.end())
    {
        return 0;
    }
    auto bm = BreakoutMode::parse(effectiveBreakout(cage, cfg));
    unsigned count = bm ? bm->count : 1;
    return count == 0 ? 0 : c->second.lanes / count;
}

} // namespace switchcore
