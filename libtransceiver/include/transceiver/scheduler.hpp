// SPDX-License-Identifier: Apache-2.0
//
// I2C access scheduler for up to ~64 cages on shared, slow buses. Optics
// management is a bandwidth problem: this decides what to read each cycle
// so presence and alarms are never starved by routine DOM polling, and one
// hung module cannot starve the others (book chapter 15.3).
#pragma once

#include <chrono>
#include <map>
#include <string>
#include <vector>

namespace transceiver
{

using Clock = std::chrono::steady_clock;
using TimePoint = Clock::time_point;
using std::chrono::milliseconds;

enum class TaskKind
{
    PresenceScan, ///< one CPLD register read covering all cages
    ReadFlags,    ///< latched interrupt flags of one module
    ReadIdentity, ///< inventory pages after insertion
    ReadDom,      ///< monitors of one module
};

struct Task
{
    TaskKind kind;
    std::string cage; ///< empty for PresenceScan
    milliseconds cost;
};

struct SchedulerPolicy
{
    milliseconds budgetPerCycle{200};
    std::chrono::seconds domInterval{30};
    milliseconds costPresence{2};
    milliseconds costFlags{4};
    milliseconds costIdentity{40};
    milliseconds costDom{20};
    unsigned isolateAfterFailures = 3;
};

struct ModuleSlot
{
    bool present = false;
    bool interruptPending = false;
    bool identified = false;
    bool isolated = false;
    unsigned consecutiveFailures = 0;
    TimePoint lastDom{};
};

class PollScheduler
{
  public:
    explicit PollScheduler(std::vector<std::string> cages,
                           SchedulerPolicy policy = {});

    void setPresent(const std::string& cage, bool present);
    void markInterrupt(const std::string& cage);
    void reportResult(const std::string& cage, TaskKind kind, bool success,
                      TimePoint now);
    /// Operator action after replacing a module or clearing a bus fault.
    void clearIsolation(const std::string& cage);

    /// Work for one cycle, highest priority first, within budget. Presence
    /// is always scanned, even if the budget is exhausted.
    std::vector<Task> nextCycle(TimePoint now) const;

    const ModuleSlot& slot(const std::string& cage) const
    {
        return slots.at(cage);
    }

  private:
    SchedulerPolicy policy;
    std::map<std::string, ModuleSlot> slots;
};

} // namespace transceiver
