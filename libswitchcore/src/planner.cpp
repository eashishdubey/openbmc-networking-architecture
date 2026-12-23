// SPDX-License-Identifier: Apache-2.0
#include "switchcore/planner.hpp"

#include "switchcore/names.hpp"

#include <algorithm>
#include <format>
#include <set>

namespace switchcore
{

namespace
{

template <class... Ts>
struct Overloaded : Ts...
{
    using Ts::operator()...;
};

std::vector<std::string> intersection(const std::vector<std::string>& a,
                                      const std::vector<std::string>& b)
{
    std::vector<std::string> out;
    for (const auto& x : a)
    {
        if (std::ranges::find(b, x) != b.end())
        {
            out.push_back(x);
        }
    }
    return out;
}

} // namespace

Plan makePlan(const SwitchConfig& from, const SwitchConfig& to,
              const PlatformDescription& platform)
{
    Plan plan;

    // 1. Remove deleted LAGs (releases their members).
    for (const auto& [name, cfg] : from.lags)
    {
        if (!to.lags.contains(name))
        {
            plan.emplace_back(OpRemoveLag{name});
        }
    }

    // 2. Release members leaving a LAG that survives, before those ports
    //    receive their own configuration in phase 5.
    for (const auto& [name, toCfg] : to.lags)
    {
        auto it = from.lags.find(name);
        if (it == from.lags.end())
        {
            continue;
        }
        auto keep = intersection(it->second.members, toCfg.members);
        if (keep.size() != it->second.members.size())
        {
            LagConfig reduced = it->second;
            reduced.members = std::move(keep);
            plan.emplace_back(OpApplyLag{name, std::move(reduced)});
        }
    }

    // 3. Breakout changes recreate ports, so they precede port config.
    std::set<std::string> changedCages;
    for (const auto& [cage, info] : platform.cages)
    {
        auto a = platform.effectiveBreakout(cage, from);
        auto b = platform.effectiveBreakout(cage, to);
        if (a != b)
        {
            changedCages.insert(cage);
            plan.emplace_back(OpSetBreakout{cage, b});
        }
    }

    // 4. Create or update VLANs before anything references them.
    for (const auto& [vid, cfg] : to.vlans)
    {
        auto it = from.vlans.find(vid);
        if (it == from.vlans.end() || it->second != cfg)
        {
            plan.emplace_back(OpApplyVlan{vid, cfg});
        }
    }

    // 5. Ports. Absent == default, so only real differences produce ops.
    std::set<std::string> keys;
    for (const auto& [k, c] : from.ports)
    {
        keys.insert(k);
    }
    for (const auto& [k, c] : to.ports)
    {
        keys.insert(k);
    }
    const auto toPorts = platform.portsFor(to);
    const std::set<std::string> toExisting(toPorts.begin(), toPorts.end());
    for (const auto& key : keys)
    {
        auto pk = PortKey::parse(key);
        const bool recreated = pk && changedCages.contains(pk->cage);
        if (recreated)
        {
            continue; // handled below
        }
        if (!toExisting.contains(key))
        {
            continue;
        }
        const auto a = from.port(key);
        const auto b = to.port(key);
        if (a != b)
        {
            plan.emplace_back(OpApplyPort{key, b});
        }
    }
    // Ports of a re-broken-out cage start from defaults in the backend.
    for (const auto& key : toPorts)
    {
        auto pk = PortKey::parse(key);
        if (pk && changedCages.contains(pk->cage))
        {
            auto cfg = to.port(key);
            if (cfg != PortConfig{})
            {
                plan.emplace_back(OpApplyPort{key, std::move(cfg)});
            }
        }
    }

    // 6. New or changed LAGs, now that members are configured.
    for (const auto& [name, toCfg] : to.lags)
    {
        auto it = from.lags.find(name);
        if (it == from.lags.end() || it->second != toCfg)
        {
            plan.emplace_back(OpApplyLag{name, toCfg});
        }
    }

    // 7. Remove VLANs nothing references any more.
    for (const auto& [vid, cfg] : from.vlans)
    {
        if (!to.vlans.contains(vid))
        {
            plan.emplace_back(OpRemoveVlan{vid});
        }
    }

    // 8. Spanning tree.
    if (from.stp != to.stp)
    {
        plan.emplace_back(OpApplyStp{to.stp});
    }
    return plan;
}

std::string objectPath(const Op& op)
{
    return std::visit(
        Overloaded{
            [](const OpSetBreakout& o) { return "breakout/" + o.cage; },
            [](const OpApplyVlan& o) { return std::format("vlans/{}", o.vid); },
            [](const OpRemoveVlan& o) {
                return std::format("vlans/{}", o.vid);
            },
            [](const OpApplyPort& o) { return "ports/" + o.key; },
            [](const OpApplyLag& o) { return "lags/" + o.name; },
            [](const OpRemoveLag& o) { return "lags/" + o.name; },
            [](const OpApplyStp&) { return std::string("stp"); },
        },
        op);
}

std::string describe(const Op& op)
{
    return std::visit(
        Overloaded{
            [](const OpSetBreakout& o) {
                return std::format("set breakout {} {}", o.cage, o.mode);
            },
            [](const OpApplyVlan& o) {
                return std::format("apply vlan {} name={}", o.vid, o.cfg.name);
            },
            [](const OpRemoveVlan& o) {
                return std::format("remove vlan {}", o.vid);
            },
            [](const OpApplyPort& o) {
                return std::format("apply port {} admin={} mode={}", o.key,
                                   toString(o.cfg.admin),
                                   toString(o.cfg.l2.mode));
            },
            [](const OpApplyLag& o) {
                return std::format("apply lag {} members={}", o.name,
                                   o.cfg.members.size());
            },
            [](const OpRemoveLag& o) {
                return std::format("remove lag {}", o.name);
            },
            [](const OpApplyStp& o) {
                return std::format("apply stp {}", toString(o.cfg.protocol));
            },
        },
        op);
}

ExecutionReport execute(const Plan& plan, Backend& backend, ExecMode mode)
{
    ExecutionReport report;
    for (const auto& op : plan)
    {
        Status s = std::visit(
            Overloaded{
                [&](const OpSetBreakout& o) {
                    return backend.applyBreakout(o.cage, o.mode);
                },
                [&](const OpApplyVlan& o) {
                    return backend.applyVlan(o.vid, o.cfg);
                },
                [&](const OpRemoveVlan& o) { return backend.removeVlan(o.vid); },
                [&](const OpApplyPort& o) {
                    return backend.applyPort(o.key, o.cfg);
                },
                [&](const OpApplyLag& o) {
                    return backend.applyLag(o.name, o.cfg);
                },
                [&](const OpRemoveLag& o) { return backend.removeLag(o.name); },
                [&](const OpApplyStp& o) { return backend.applyStp(o.cfg); },
            },
            op);
        if (s)
        {
            ++report.applied;
            continue;
        }
        report.errors.push_back(describe(op) + ": " + s.error().message);
        if (mode == ExecMode::StopOnError)
        {
            break;
        }
    }
    return report;
}

} // namespace switchcore
