// SPDX-License-Identifier: Apache-2.0
//
// Pure policy for the three observability streams (events, telemetry,
// health) plus the "why is this port not forwarding" explanation.
#pragma once

#include "switchcore/backend.hpp"
#include "switchcore/clock.hpp"
#include "switchcore/types.hpp"

#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <vector>

namespace switchcore
{

// --- Flap dampening
// -----------------------------------------------------------

struct DampeningPolicy
{
    unsigned maxTransitions = 5;
    std::chrono::seconds window{10};
    std::chrono::seconds holdDown{30};
};

enum class DampDecision
{
    Emit,           ///< log the link event normally
    StartDampening, ///< log PortFlapDampened once, then stay quiet
    Suppress,       ///< drop the event
};

class FlapDampener
{
  public:
    explicit FlapDampener(DampeningPolicy policy = {}) : policy(policy) {}

    DampDecision onTransition(const std::string& port, TimePoint now);
    bool dampened(const std::string& port, TimePoint now) const;

  private:
    struct PortHistory
    {
        std::deque<TimePoint> transitions;
        TimePoint suppressedUntil{};
        bool suppressed = false;
    };
    DampeningPolicy policy;
    std::map<std::string, PortHistory> ports;
};

// --- Health rollup -----------------------------------------------------------

enum class Health
{
    OK,
    Warning,
    Critical,
};

Health worst(Health a, Health b);
Health rollup(const std::vector<Health>& children);

struct HealthThresholds
{
    std::chrono::seconds uplinkDownCritical{60};
    double fecUncorrectablePerSecondCritical = 1.0;
    double fecCorrectedPerSecondWarning = 1.0e6;
};

struct PortHealthInput
{
    PortType type = PortType::FrontPanel;
    AdminState admin = AdminState::Down;
    OperState oper = OperState::Down;
    std::chrono::seconds operDownFor{0};
    bool flapDampened = false;
    double fecUncorrectablePerSecond = 0;
    double fecCorrectedPerSecond = 0;
    Health optics = Health::OK;
};

Health portHealth(const PortHealthInput& in, const HealthThresholds& t = {});

struct LagHealthInput
{
    unsigned operMembers = 0;
    unsigned configuredMembers = 0;
    unsigned minLinks = 1;
};

Health lagHealth(const LagHealthInput& in);

// --- Counters ----------------------------------------------------------------

/// Delta between two readings of a free-running counter `widthBits` wide,
/// tolerating exactly one wrap.
uint64_t counterDelta(uint64_t previous, uint64_t current,
                      unsigned widthBits = 64);

class CounterTracker
{
  public:
    /// Returns per-second rates since the previous snapshot of this port
    /// (empty on the first snapshot or after clear()).
    std::map<std::string, double> update(const std::string& port,
                                         const CounterSnapshot& snapshot);
    void clear(const std::string& port);

  private:
    std::map<std::string, CounterSnapshot> last;
};

// --- Forwarding explanation
// ----------------------------------------------------

enum class BlockedReason
{
    AdminDown,
    ModuleAbsent,
    LinkDown,
    BpduGuard,
    StpDiscarding,
    LagNotCollecting,
    StormControl,
};

std::string_view toString(BlockedReason r);

/// Every reason this port is not forwarding traffic right now, most
/// fundamental first. Empty means forwarding.
std::vector<BlockedReason> forwardingBlockedReasons(const PortConfig& cfg,
                                                    const PortState& state,
                                                    bool isLagMember);

} // namespace switchcore
