// SPDX-License-Identifier: Apache-2.0
#include "switchbe/fake_backend.hpp"

#include "switchcore/registry.hpp"

#include <algorithm>
#include <format>

namespace switchbe
{

using namespace switchcore;

Capabilities fullCapabilities()
{
    Capabilities c;
    for (auto f : {feature::SpeedConfig, feature::FecConfig, feature::AutoNeg,
                   feature::Breakout, feature::FecRS544, feature::LagLacp,
                   feature::StpStp, feature::StpRstp, feature::StpMstp,
                   feature::StormControl, feature::FdbQuery})
    {
        c.features.emplace(f);
    }
    c.perLaneSpeedsMbps = {10000, 25000, 50000, 100000};
    return c;
}

FakeBackend::FakeBackend() : FakeBackend(fullCapabilities()) {}

FakeBackend::FakeBackend(Capabilities caps) : caps(std::move(caps)) {}

void FakeBackend::failNext(const std::string& method, unsigned times)
{
    failures[method] += times;
}

Status FakeBackend::check(const std::string& method)
{
    calls.push_back(method);
    if (auto it = failures.find(method); it != failures.end() && it->second > 0)
    {
        --it->second;
        return fail(std::string(msg::BackendApplyFailed),
                    "injected failure in " + method);
    }
    return ok();
}

Status FakeBackend::init(const PlatformDescription& p)
{
    platform = p;
    observed = SwitchConfig{};
    return ok();
}

Status FakeBackend::warmReattach()
{
    if (!warmCapable)
    {
        return fail(std::string(msg::NotSupported), "cold start only");
    }
    return ok();
}

Status FakeBackend::applyBreakout(const std::string& cage,
                                  const std::string& mode)
{
    if (auto s = check("applyBreakout"); !s)
    {
        return s;
    }
    // Breakout destroys the cage's logical ports; new ones start default.
    std::erase_if(observed.ports,
                  [&](const auto& kv)
                  {
                      auto pk = PortKey::parse(kv.first);
                      return pk && pk->cage == cage;
                  });
    observed.breakout[cage] = mode;
    return ok();
}

Status FakeBackend::applyVlan(uint16_t vid, const VlanConfig& cfg)
{
    if (auto s = check("applyVlan"); !s)
    {
        return s;
    }
    observed.vlans[vid] = cfg;
    return ok();
}

Status FakeBackend::removeVlan(uint16_t vid)
{
    if (auto s = check("removeVlan"); !s)
    {
        return s;
    }
    if (observed.vlans.erase(vid) == 0)
    {
        return fail(std::string(msg::BackendApplyFailed),
                    std::format("VLAN {} does not exist", vid));
    }
    return ok();
}

Status FakeBackend::applyPort(const std::string& key, const PortConfig& cfg)
{
    if (auto s = check("applyPort"); !s)
    {
        return s;
    }
    if (cfg == PortConfig{})
    {
        observed.ports.erase(key);
    }
    else
    {
        observed.ports[key] = cfg;
    }
    return ok();
}

Status FakeBackend::applyLag(const std::string& name, const LagConfig& cfg)
{
    if (auto s = check("applyLag"); !s)
    {
        return s;
    }
    observed.lags[name] = cfg;
    return ok();
}

Status FakeBackend::removeLag(const std::string& name)
{
    if (auto s = check("removeLag"); !s)
    {
        return s;
    }
    if (observed.lags.erase(name) == 0)
    {
        return fail(std::string(msg::BackendApplyFailed),
                    "LAG " + name + " does not exist");
    }
    return ok();
}

Status FakeBackend::applyStp(const StpConfig& cfg)
{
    if (auto s = check("applyStp"); !s)
    {
        return s;
    }
    observed.stp = cfg;
    return ok();
}

Result<SwitchConfig> FakeBackend::observedConfig()
{
    return observed;
}

Result<PortState> FakeBackend::portState(const std::string& key)
{
    PortState st;
    const auto cfg = observed.port(key);
    st.oper = cfg.admin == AdminState::Up ? OperState::Up : OperState::Down;
    st.negotiatedSpeedMbps = cfg.speedMbps;
    st.operFec = cfg.fec == Fec::Auto ? Fec::RS528 : cfg.fec;
    st.lagCollecting =
        observed.lagOf(key).has_value() && st.oper == OperState::Up;
    return st;
}

Result<CounterSnapshot> FakeBackend::counters(const std::string& key)
{
    auto& base = counterBase[key];
    base += 1000;
    CounterSnapshot s;
    s.collectedAtUs = base * 1000;
    s.values = {{"InOctets", base * 1500},
                {"InPkts", base},
                {"InErrors", 0},
                {"InDiscards", 0},
                {"OutOctets", base * 1500},
                {"OutPkts", base},
                {"OutErrors", 0},
                {"OutDiscards", 0},
                {"FCSErrors", 0}};
    return s;
}

namespace
{
bool matches(const FdbEntry& e, const FdbFilter& f)
{
    return (!f.vlan || e.vlan == *f.vlan) && (!f.port || e.port == *f.port) &&
           (!f.mac || e.mac == *f.mac);
}
} // namespace

Result<std::vector<FdbEntry>> FakeBackend::fdb(const FdbFilter& filter,
                                               uint32_t offset, uint32_t limit)
{
    std::vector<FdbEntry> out;
    uint32_t skipped = 0;
    for (const auto& e : fdbEntries)
    {
        if (!matches(e, filter))
        {
            continue;
        }
        if (skipped++ < offset)
        {
            continue;
        }
        if (out.size() >= limit)
        {
            break;
        }
        out.push_back(e);
    }
    return out;
}

Status FakeBackend::fdbFlush(const FdbFilter& filter)
{
    std::erase_if(fdbEntries, [&](const FdbEntry& e)
                  { return !e.isStatic && matches(e, filter); });
    return ok();
}

void FakeBackend::subscribe(std::function<void(const BackendEvent&)> cb)
{
    callback = std::move(cb);
}

void FakeBackend::learn(FdbEntry entry)
{
    fdbEntries.push_back(std::move(entry));
}

void FakeBackend::inject(const BackendEvent& event)
{
    if (callback)
    {
        callback(event);
    }
}

} // namespace switchbe
