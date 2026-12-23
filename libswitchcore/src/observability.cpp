// SPDX-License-Identifier: Apache-2.0
#include "switchcore/observability.hpp"

#include <algorithm>
#include <limits>

namespace switchcore
{

// --- Flap dampening -------------------------------------------------------------

DampDecision FlapDampener::onTransition(const std::string& port, TimePoint now)
{
    auto& h = ports[port];
    if (h.suppressed && now >= h.suppressedUntil)
    {
        h.suppressed = false;
        h.transitions.clear();
    }
    while (!h.transitions.empty() && now - h.transitions.front() > policy.window)
    {
        h.transitions.pop_front();
    }
    h.transitions.push_back(now);

    if (h.suppressed)
    {
        h.suppressedUntil = now + policy.holdDown; // still unstable
        return DampDecision::Suppress;
    }
    // maxTransitions are allowed per window; the next one starts dampening.
    if (h.transitions.size() > policy.maxTransitions)
    {
        h.suppressed = true;
        h.suppressedUntil = now + policy.holdDown;
        return DampDecision::StartDampening;
    }
    return DampDecision::Emit;
}

bool FlapDampener::dampened(const std::string& port, TimePoint now) const
{
    auto it = ports.find(port);
    return it != ports.end() && it->second.suppressed &&
           now < it->second.suppressedUntil;
}

// --- Health ----------------------------------------------------------------------

Health worst(Health a, Health b)
{
    return static_cast<int>(a) >= static_cast<int>(b) ? a : b;
}

Health rollup(const std::vector<Health>& children)
{
    Health h = Health::OK;
    for (auto c : children)
    {
        h = worst(h, c);
    }
    return h;
}

Health portHealth(const PortHealthInput& in, const HealthThresholds& t)
{
    Health h = Health::OK;
    if (in.admin == AdminState::Down)
    {
        return h; // administratively down is not unhealthy
    }
    const bool down = in.oper != OperState::Up;
    if (down && in.type == PortType::Uplink)
    {
        // A short outage is a warning; a sustained one cuts the rack off.
        h = worst(h, in.operDownFor >= t.uplinkDownCritical ? Health::Critical
                                                            : Health::Warning);
    }
    if (in.fecUncorrectablePerSecond > t.fecUncorrectablePerSecondCritical)
    {
        h = worst(h, Health::Critical);
    }
    if (in.flapDampened ||
        in.fecCorrectedPerSecond > t.fecCorrectedPerSecondWarning)
    {
        h = worst(h, Health::Warning);
    }
    return worst(h, in.optics);
}

Health lagHealth(const LagHealthInput& in)
{
    if (in.operMembers < in.minLinks)
    {
        return Health::Critical;
    }
    if (in.operMembers < in.configuredMembers)
    {
        return Health::Warning;
    }
    return Health::OK;
}

// --- Counters ----------------------------------------------------------------------

uint64_t counterDelta(uint64_t previous, uint64_t current, unsigned widthBits)
{
    if (current >= previous)
    {
        return current - previous;
    }
    if (widthBits >= 64)
    {
        return std::numeric_limits<uint64_t>::max() - previous + current + 1;
    }
    const uint64_t modulus = uint64_t{1} << widthBits;
    return modulus - previous + current;
}

std::map<std::string, double>
    CounterTracker::update(const std::string& port,
                           const CounterSnapshot& snapshot)
{
    std::map<std::string, double> rates;
    auto it = last.find(port);
    if (it != last.end() && snapshot.collectedAtUs > it->second.collectedAtUs)
    {
        const double seconds =
            static_cast<double>(snapshot.collectedAtUs -
                                it->second.collectedAtUs) /
            1e6;
        for (const auto& [name, value] : snapshot.values)
        {
            auto prev = it->second.values.find(name);
            if (prev != it->second.values.end())
            {
                rates[name] =
                    static_cast<double>(counterDelta(prev->second, value)) /
                    seconds;
            }
        }
    }
    last[port] = snapshot;
    return rates;
}

void CounterTracker::clear(const std::string& port)
{
    last.erase(port);
}

// --- Forwarding explanation -------------------------------------------------------

std::string_view toString(BlockedReason r)
{
    switch (r)
    {
        case BlockedReason::AdminDown:
            return "AdminDown";
        case BlockedReason::ModuleAbsent:
            return "ModuleAbsent";
        case BlockedReason::LinkDown:
            return "LinkDown";
        case BlockedReason::BpduGuard:
            return "BPDUGuard";
        case BlockedReason::StpDiscarding:
            return "STPDiscarding";
        case BlockedReason::LagNotCollecting:
            return "LAGNotCollecting";
        case BlockedReason::StormControl:
            return "StormControl";
    }
    return "Unknown";
}

std::vector<BlockedReason> forwardingBlockedReasons(const PortConfig& cfg,
                                                    const PortState& state,
                                                    bool isLagMember)
{
    std::vector<BlockedReason> r;
    if (cfg.admin == AdminState::Down)
    {
        r.push_back(BlockedReason::AdminDown);
    }
    if (state.moduleAbsent)
    {
        r.push_back(BlockedReason::ModuleAbsent);
    }
    if (state.oper != OperState::Up)
    {
        r.push_back(BlockedReason::LinkDown);
    }
    if (state.bpduGuardTripped)
    {
        r.push_back(BlockedReason::BpduGuard);
    }
    if (state.stp == StpPortState::Blocking ||
        state.stp == StpPortState::Discarding ||
        state.stp == StpPortState::Listening)
    {
        r.push_back(BlockedReason::StpDiscarding);
    }
    if (isLagMember && !state.lagCollecting)
    {
        r.push_back(BlockedReason::LagNotCollecting);
    }
    if (state.stormSuppressing)
    {
        r.push_back(BlockedReason::StormControl);
    }
    return r;
}

} // namespace switchcore
